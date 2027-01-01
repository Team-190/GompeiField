#include "gompeifield/fieldradio/controller.hpp"

#include <algorithm>
#include <system_error>
#include <utility>

#include "gompeifield/fieldradio/render.hpp"
#include "gompeifield/util/files.hpp"

namespace gompeifield::fieldradio {
namespace {

constexpr int kRobotRadioHost = 1;
constexpr int kRobotControllerHost = 2;
constexpr const char* kInternetHost = "openwrt.org";  // by name, so DNS is tested too

std::string count(std::size_t n) { return std::to_string(n) + (n == 1 ? " change" : " changes"); }

json listOf(const std::vector<Change>& changes) {
  json out(jsoncons::json_array_arg);
  for (const auto& change : changes) {
    out.push_back(describe(change));
  }
  return out;
}

}  // namespace

Controller::Controller(std::filesystem::path dataDir, Log log, ControllerOptions options)
    : dataDir_(std::move(dataDir)), log_(std::move(log)), options_(std::move(options)) {}

void Controller::configure(const json& config, const json& field) {
  // A change waiting for its confirmation keeps its own address and session.
  router_.reset();
  nextPoll_ = {};
  try {
    config_ = parseConfig(config, field);
    setupProblem_.clear();
  } catch (const SetupError& e) {
    config_.reset();
    setupProblem_ = e.what();
    snapshot_ = {};
    snapshot_.routerStatus = "not set up";
    snapshot_.problem = setupProblem_;
  }
}

Endpoint Controller::endpoint(const std::string& address) const {
  return {address, config_->port, config_->certificateSha256, options_.timeout};
}

std::string Controller::teamAddress() const {
  return options_.teamAddress.empty() ? config_->routerAddress() : options_.teamAddress;
}

Router& Controller::connect() {
  if (router_) {
    return *router_;
  }
  const std::string password = readSecret(secretsFile(), config_->routerPasswordRef);
  try {
    router_ = std::make_unique<Router>(endpoint(teamAddress()), config_->user, password);
  } catch (const RouterError& e) {
    if (e.kind() != RouterError::Kind::kUnreachable) {
      throw;
    }
    // Not set up yet, or back at its factory settings.
    router_ = std::make_unique<Router>(endpoint(config_->setupAddress), config_->user, password);
  }
  log_("connected to the router at " + router_->address() + ": " + router_->version());
  return *router_;
}

UciState Controller::wanted(const UciState& current) const {
  const std::string wifiPassword =
      config_->radios.empty() ? "" : readSecret(secretsFile(), config_->wifiPasswordRef);
  return render(*config_, wifiPassword, current);
}

void Controller::fail(const std::exception& error) {
  const auto* routerError = dynamic_cast<const RouterError*>(&error);
  snapshot_.routerUp = false;
  snapshot_.routerStatus = "not set up";
  if (routerError != nullptr) {
    switch (routerError->kind()) {
      case RouterError::Kind::kUnreachable:
        snapshot_.routerStatus = "unreachable";
        break;
      case RouterError::Kind::kUntrusted:
        snapshot_.routerStatus = "not trusted";
        break;
      case RouterError::Kind::kDenied:
        snapshot_.routerStatus = "login refused";
        break;
      case RouterError::Kind::kFailed:
        snapshot_.routerStatus = "error";
        break;
    }
  }
  snapshot_.uplink = {};
  snapshot_.downloadMbps = 0;
  snapshot_.uploadMbps = 0;
  snapshot_.clients = 0;
  snapshot_.robotRadio = false;
  snapshot_.robotController = false;
  if (snapshot_.problem != error.what()) {
    snapshot_.problem = error.what();
    log_(snapshot_.problem);
  }
  router_.reset();  // log in again next time
}

void Controller::tick() {
  if (!config_) {
    return;
  }
  const auto now = Clock::now();
  if (pending_) {
    if (now >= pending_->confirmFrom) {
      confirmPending();
    }
    return;
  }
  if (now < nextPoll_) {
    return;
  }
  try {
    poll();
  } catch (const std::exception& e) {
    fail(e);
  }
  nextPoll_ = Clock::now() + std::chrono::duration_cast<Clock::duration>(
                                 std::chrono::duration<double>(config_->pollIntervalS));
}

void Controller::readRates(const UplinkStatus& now) {
  const auto at = Clock::now();
  const double seconds = std::chrono::duration<double>(at - ratesAt_).count();
  const auto rate = [&](std::int64_t before, std::int64_t after) {
    // The counters start over with the router or its interface.
    return after < before ? 0.0 : static_cast<double>(after - before) * 8 / 1e6 / seconds;
  };
  const bool known = now.up && snapshot_.uplink.up;
  snapshot_.downloadMbps = known ? rate(snapshot_.uplink.receivedBytes, now.receivedBytes) : 0;
  snapshot_.uploadMbps = known ? rate(snapshot_.uplink.sentBytes, now.sentBytes) : 0;
  snapshot_.uplink = now;
  ratesAt_ = at;
}

void Controller::poll() {
  Router& router = connect();
  const UciState current = router.readState();
  const auto changes = diff(current, wanted(current));
  snapshot_.pendingChanges = static_cast<int>(changes.size());
  snapshot_.networkStatus = changes.empty() ? "applied" : count(changes.size()) + " to apply";
  readRates(router.uplink());
  snapshot_.clients = router.leaseCount();
  snapshot_.robotRadio = router.ping(config_->address(kRobotRadioHost));
  snapshot_.robotController = router.ping(config_->address(kRobotControllerHost));
  snapshot_.routerUp = true;
  snapshot_.routerStatus = "connected";
  // A robot that's off is normal, so it isn't a problem.
  snapshot_.problem = !changes.empty() ? "the router doesn't have this config yet: apply it"
                      : config_->uplink && !snapshot_.uplink.up ? "no internet uplink"
                                                                : "";
}

void Controller::confirmPending() {
  std::string why;
  try {
    // A new connection each time: the network under the last one changed.
    Router router(endpoint(pending_->address), pending_->session);
    router.confirm();
    log_("the router kept the new settings, at " + pending_->address);
    pending_.reset();
    nextPoll_ = {};
    return;
  } catch (const RouterError& e) {
    why = e.what();
  }
  if (Clock::now() < pending_->deadline) {
    return;  // it may still be coming up
  }
  snapshot_.networkStatus = "undone by the router";
  snapshot_.problem = "couldn't reach the router at " + pending_->address +
                      " with the new settings, so it went back to the old ones (" + why + ")";
  log_(snapshot_.problem);
  pending_.reset();
  // Leave that on show for a moment, and the router time to go back.
  nextPoll_ = Clock::now() + options_.applyHoldoff;
}

// Runs an action, turning what goes wrong into its answer.
Outcome Controller::guarded(const std::function<Outcome()>& work) {
  if (!config_) {
    return {false, setupProblem_};
  }
  if (pending_) {
    return {false, "still applying the last change"};
  }
  try {
    return work();
  } catch (const std::exception& e) {
    fail(e);
    return {false, e.what()};
  }
}

void Controller::startApply(Router& router, const std::vector<Change>& changes,
                            const std::string& address) {
  const std::chrono::seconds timeout(config_->confirmTimeoutS);
  router.apply(changes, timeout);
  const auto now = Clock::now();
  pending_ = Pending{address, router.session(), now + options_.applyHoldoff, now + timeout};
  router_.reset();
  snapshot_.networkStatus = "applying";
  log_("applying " + count(changes.size()));
}

Outcome Controller::applyNetwork(bool preview) {
  return guarded([&]() -> Outcome {
    Router& router = connect();
    const UciState current = router.readState();
    const auto changes = diff(current, wanted(current));
    json data(jsoncons::json_object_arg);
    data["changes"] = listOf(changes);
    if (changes.empty()) {
      return {true, "nothing to change", data};
    }
    if (preview) {
      return {true, count(changes.size()) + " to apply", data};
    }
    data["backup"] = saveBackup(current);
    startApply(router, changes, teamAddress());
    return {true, "applying " + count(changes.size()) + "; network/status shows how it ends", data};
  });
}

// Backups hold the WiFi password, so only their owner may read them.
std::string Controller::saveBackup(const UciState& state) const {
  json packages(jsoncons::json_object_arg);
  for (const auto& [name, package] : state) {
    packages[name] = packageToUbus(package);
  }
  json file(jsoncons::json_object_arg);
  file["version"] = 1;
  file["packages"] = packages;
  // Names sort by age.
  const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::system_clock::now().time_since_epoch())
                       .count();
  const std::string name = "router-" + std::to_string(now);
  std::string error;
  if (!util::writeFileAtomic(dataDir_ / "backups" / (name + ".json"), file.to_string(), &error,
                             util::FileAccess::kOwnerOnly)) {
    throw SetupError("can't save a backup, so nothing was changed: " + error);
  }
  return name;
}

Outcome Controller::backup() {
  return guarded([&]() -> Outcome {
    json data(jsoncons::json_object_arg);
    data["backup"] = saveBackup(connect().readState());
    return {true, "saved " + data["backup"].as<std::string>(), data};
  });
}

Outcome Controller::restore(const std::string& name) {
  return guarded([&]() -> Outcome {
    // Only names from the folder itself count, so a name can't be a path.
    std::vector<std::string> names;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dataDir_ / "backups", ec)) {
      names.push_back(entry.path().stem().string());
    }
    std::ranges::sort(names);
    if (names.empty()) {
      return {false, "there are no backups"};
    }
    const std::string chosen = name.empty() ? names.back() : name;
    if (std::ranges::find(names, chosen) == names.end()) {
      return {false, "there's no backup called " + chosen};
    }
    UciState target;
    try {
      const json file =
          json::parse(util::readFile(dataDir_ / "backups" / (chosen + ".json")).value_or(""));
      for (const auto& package : file.at("packages").object_range()) {
        target[std::string(package.key())] = packageFromUbus(package.value());
      }
    } catch (const jsoncons::json_exception&) {
      return {false, "the backup " + chosen + " is damaged"};
    }

    Router& router = connect();
    const UciState current = router.readState();
    const auto changes = diff(current, target);
    json data(jsoncons::json_object_arg);
    data["restored"] = chosen;
    data["changes"] = listOf(changes);
    if (changes.empty()) {
      return {true, "the router already matches " + chosen, data};
    }
    data["backup"] = saveBackup(current);
    // From before this tool set it up: the router moves back.
    const bool ours = target["network"].contains(kTeamInterface);
    startApply(router, changes, ours ? teamAddress() : config_->setupAddress);
    return {true, "restoring " + chosen, data};
  });
}

Outcome Controller::testUplink() {
  return guarded([&]() -> Outcome {
    Router& router = connect();
    if (router.ping(kInternetHost)) {
      return {true, std::string("the router reaches ") + kInternetHost};
    }
    return {false, std::string("the router can't reach ") + kInternetHost};
  });
}

}  // namespace gompeifield::fieldradio
