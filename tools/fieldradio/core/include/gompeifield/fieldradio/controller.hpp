#pragma once

#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "gompeifield/fieldradio/config.hpp"
#include "gompeifield/fieldradio/router.hpp"
#include "gompeifield/fieldradio/uci.hpp"

namespace gompeifield::fieldradio {

// What the tool shows; main.cpp publishes it.
struct Snapshot {
  bool routerUp = false;
  std::string routerStatus = "starting";
  std::string networkStatus = "unknown";
  int pendingChanges = 0;
  UplinkStatus uplink;
  double downloadMbps = 0;
  double uploadMbps = 0;
  int clients = 0;
  bool robotRadio = false;
  bool robotController = false;
  std::string problem;  // why it's not all fine; empty if it is
};

struct Outcome {
  bool ok = true;
  std::string message;
  json data = json(jsoncons::json_object_arg);
};

struct ControllerOptions {
  // How long the router gets to load new settings before the tool looks for
  // it. Confirming sooner could go through on the old network.
  std::chrono::milliseconds applyHoldoff{4000};
  std::chrono::milliseconds timeout{2000};
  // Tests: where to find the router instead of at 10.TE.AM.<router_host>.
  std::string teamAddress{};
};

// Everything the tool does, without the SDK: call it from one thread.
//
// Applying is safe to interrupt at any point. The router undoes a change that
// isn't confirmed in time, and the tool confirms only after reaching the
// router at the address it has with the new settings.
class Controller {
 public:
  using Log = std::function<void(const std::string&)>;

  Controller(std::filesystem::path dataDir, Log log, ControllerOptions options = {});

  void configure(const json& config, const json& field);
  // Call about once a second. Confirms a change, or polls when it's time to.
  void tick();
  [[nodiscard]] const Snapshot& snapshot() const { return snapshot_; }

  Outcome applyNetwork(bool preview);
  Outcome backup();
  Outcome restore(const std::string& name);  // empty: the newest
  Outcome testUplink();

 private:
  using Clock = std::chrono::steady_clock;

  struct Pending {
    std::string address;  // the router's, with the new settings
    std::string session;
    Clock::time_point confirmFrom;
    Clock::time_point deadline;
  };

  [[nodiscard]] Endpoint endpoint(const std::string& address) const;
  [[nodiscard]] std::string teamAddress() const;
  Router& connect();
  void poll();
  void readRates(const UplinkStatus& now);
  void confirmPending();
  Outcome guarded(const std::function<Outcome()>& work);
  void fail(const std::exception& error);
  std::string saveBackup(const UciState& state) const;
  void startApply(Router& router, const std::vector<Change>& changes, const std::string& address);
  [[nodiscard]] UciState wanted(const UciState& current) const;
  [[nodiscard]] std::filesystem::path secretsFile() const { return dataDir_ / "secrets.json"; }

  std::filesystem::path dataDir_;
  Log log_;
  ControllerOptions options_;

  std::optional<Config> config_;
  std::string setupProblem_ = "waiting for the hub's config";
  std::unique_ptr<Router> router_;
  std::optional<Pending> pending_;
  Clock::time_point nextPoll_{};
  Clock::time_point ratesAt_{};
  Snapshot snapshot_;
};

}  // namespace gompeifield::fieldradio
