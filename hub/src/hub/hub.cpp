// Hub lifecycle and the loop thread: tool processes, supervisors, events.

#include <httplib.h>

#include <algorithm>
#include <cstdio>
#include <system_error>

#include "gompeifield/supervisor/dependency_order.hpp"
#ifdef GOMPEIFIELD_HAS_TLS
#include "gompeifield/tls/certificate.hpp"
#endif
#include "gompeifield/util/files.hpp"
#include "gompeifield/util/time.hpp"
#include "gompeifield/version.hpp"
#include "hub_impl.hpp"

namespace gompeifield::hub {

namespace fs = std::filesystem;
using supervisor::CommandKind;
using supervisor::ToolState;

namespace {

constexpr auto kLoopPeriod = std::chrono::milliseconds(100);

fs::path absoluteOrSame(const fs::path& path) {
  std::error_code ec;
  auto abs = fs::absolute(path, ec);
  // LCOV_EXCL_BR_LINE: only fails without a working directory
  return ec ? path : abs.lexically_normal();
}

std::string loopbackFor(const std::string& bindAddress) {
  // LCOV_EXCL_BR_LINE: "::" needs IPv6, which containers often lack
  if (bindAddress == "0.0.0.0" || bindAddress == "::") {
    return "127.0.0.1";
  }
  return bindAddress;
}

bool isUp(ToolState state) { return state == ToolState::kRunning || state == ToolState::kDegraded; }

// ntcore only logs a busy port, so check before starting the NT4 server.
bool tcpPortFree(const std::string& bindAddress, int port) {
  const auto sock = ::socket(AF_INET, SOCK_STREAM, 0);
  if (sock == INVALID_SOCKET) {
    return true;  // LCOV_EXCL_LINE: can't tell; let ntcore try
  }
#ifndef _WIN32
  // libuv (ntcore) sets SO_REUSEADDR too, so match it.
  int one = 1;
  ::setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#endif
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(static_cast<std::uint16_t>(port));
  if (bindAddress == "0.0.0.0" || ::inet_pton(AF_INET, bindAddress.c_str(), &addr.sin_addr) != 1) {
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
  }
  const bool free = ::bind(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0;
  httplib::detail::close_socket(sock);
  return free;
}

}  // namespace

Hub::Impl::Impl(HubOptions opts) : options(std::move(opts)) {
  for (auto& dir : options.toolsDirs) {
    dir = absoluteOrSame(dir);
  }
  options.dataDir = absoluteOrSame(options.dataDir);
  if (options.bindAddress.empty()) {
    options.bindAddress = "0.0.0.0";  // the HTTP server would take "" as IPv6 only
  }
}

Hub::Impl::~Impl() {
  if (server) {
    server->stop();
  }
  if (serverThread.joinable()) {
    serverThread.join();  // LCOV_EXCL_LINE: run() already has, unless it threw
  }
  stopEventSender();
  // ToolRuntime destructors kill any process that is still running.
  const std::lock_guard<std::mutex> lock(stateMutex);
  tools.clear();
}

void Hub::Impl::log(LogLevel level, const std::string& message) {
  const std::lock_guard<std::mutex> lock(hubLogMutex);
  std::fprintf(stderr, "%s %-5s hub: %s\n", util::nowRfc3339().c_str(),
               std::string(toString(level)).c_str(), message.c_str());
  std::fflush(stderr);
}

void Hub::Impl::toolLog(const std::string& toolId, LogLevel level, LogSource source,
                        std::string message, jsoncons::json fields) {
  LogLine line{std::chrono::system_clock::now(), level, std::move(message), std::move(fields),
               source};
  const auto json = line.toJson();
  logs->append(toolId, std::move(line));
  broadcast("tool.log", toolId, json);
}

void Hub::Impl::broadcast(const std::string& event, const std::string& toolId,
                          const jsoncons::json& data) {
  jsoncons::json message(jsoncons::json_object_arg);
  message["type"] = "event";
  message["event"] = event;
  if (!toolId.empty()) {
    message["tool_id"] = toolId;
  }
  message["data"] = data;
  {
    const std::lock_guard<std::mutex> lock(eventMutex);
    // LCOV_EXCL_BR_LINE: needs 10,000 unsent events
    if (eventQueue.size() >= 10000) {
      // Nobody is keeping up; drop the oldest.
      eventQueue.pop_front();  // LCOV_EXCL_LINE: needs 10,000 unsent events
    }
    eventQueue.push_back(std::move(message));
  }
  eventCv.notify_one();
}

void Hub::Impl::startEventSender() {
  eventThread = std::thread([this] {
    std::unique_lock<std::mutex> lock(eventMutex);
    while (true) {
      eventCv.wait(lock, [this] { return eventStop || !eventQueue.empty(); });
      if (eventQueue.empty()) {
        return;  // stopping, and everything was sent
      }
      auto message = std::move(eventQueue.front());
      eventQueue.pop_front();
      lock.unlock();
      std::vector<std::shared_ptr<Connection>> targets;
      {
        const std::lock_guard<std::mutex> subscribersLock(subscribersMutex);
        targets.reserve(subscribers.size());
        for (const auto& subscriber : subscribers) {
          targets.push_back(subscriber);
        }
      }
      for (const auto& target : targets) {
        target->send(message);
      }
      lock.lock();
    }
  });
}

void Hub::Impl::stopEventSender() {
  {
    const std::lock_guard<std::mutex> lock(eventMutex);
    eventStop = true;
  }
  eventCv.notify_one();
  if (eventThread.joinable()) {
    eventThread.join();
  }
}

jsoncons::json Hub::Impl::configureMessage(const ToolRuntime& tool) const {
  jsoncons::json message(jsoncons::json_object_arg);
  message["type"] = "configure";
  message["config"] = tool.config->current().toJson();
  message["field"] = field->current();
  return message;
}

void Hub::Impl::completeCalls(const std::string& toolId) {
  const std::lock_guard<std::mutex> lock(callsMutex);
  for (auto it = calls.begin(); it != calls.end();) {
    if (it->second->toolId == toolId) {
      // LCOV_EXCL_BR_LINE: finished calls are taken out at once
      if (!it->second->done) {
        it->second->done = true;
        it->second->promise.set_value(CallOutcome{});
      }
      it = calls.erase(it);
    } else {
      ++it;
    }
  }
}

void Hub::Impl::post(Event event) {
  {
    const std::lock_guard<std::mutex> lock(queueMutex);
    queue.push_back(std::move(event));
  }
  queueCv.notify_one();
}

void Hub::Impl::execute(ToolRuntime& tool, const supervisor::Commands& commands) {
  for (const auto& command : commands) {
    switch (command.kind) {
      case CommandKind::kSpawn:
        spawn(tool);
        break;
      case CommandKind::kSendShutdown:
        if (tool.connection) {
          jsoncons::json message(jsoncons::json_object_arg);
          message["type"] = "shutdown";
          message["deadline_ms"] = command.shutdownDeadline.count();
          outbox.emplace_back(tool.connection, std::move(message));
        }
        break;
      case CommandKind::kKill:
        // LCOV_EXCL_BR_LINE: a race with the process ending
        if (tool.process && tool.process->running()) {
          toolLog(tool.tool->manifest.id, LogLevel::kWarn, LogSource::kHub,
                  "ending the process: " + tool.supervisor->reason());
          tool.process->kill();
        }
        break;
    }
  }
}

void Hub::Impl::spawn(ToolRuntime& tool) {
  const std::string id = tool.tool->manifest.id;
  const auto& manifest = tool.tool->manifest;
  tool.process.reset();
  if (manifest.pythonRuntime && options.python.empty()) {
    const std::string error =
        "it's a Python tool, and this hub has no Python runtime set (python in the hub config, "
        "or --python)";
    toolLog(id, LogLevel::kError, LogSource::kHub, "can't start: " + error);
    execute(tool, tool.supervisor->onSpawnFailed(error));
    return;
  }
  const std::uint64_t launch = ++tool.launch;

  const fs::path toolData = options.dataDir / "tools" / id / "data";
  std::error_code ec;
  fs::create_directories(toolData, ec);

  platform::ProcessSpec spec;
  spec.executable = tool.tool->executable;
  spec.args = manifest.args;
  spec.workingDirectory = tool.tool->dir;
  spec.environment = platform::baseEnvironment();
  if (manifest.pythonRuntime) {
    // python -u <script> [args]: unbuffered, so log lines arrive as written.
    spec.executable = options.python;
    spec.args.insert(spec.args.begin(), {"-u", tool.tool->executable.string()});
#ifdef _WIN32
    constexpr char kSeparator = ';';
#else
    constexpr char kSeparator = ':';
#endif
    std::string path;
    std::error_code libEc;
    if (fs::is_directory(tool.tool->dir / "lib", libEc)) {
      path = (tool.tool->dir / "lib").string();
    }
    for (const auto& dir : options.pythonPath) {
      path += (path.empty() ? "" : std::string(1, kSeparator)) + dir.string();
    }
    if (!path.empty()) {
      spec.environment["PYTHONPATH"] = path;
    }
    spec.environment["PYTHONNOUSERSITE"] = "1";
    spec.environment["PYTHONDONTWRITEBYTECODE"] = "1";
  }
  spec.environment["GOMPEIFIELD_HUB_URL"] = hubUrl;
  spec.environment["GOMPEIFIELD_TOOL_ID"] = id;
  spec.environment["GOMPEIFIELD_TOKEN"] = tokens.issue(id);
  spec.environment["GOMPEIFIELD_NT_SERVER"] = ntServer;
  spec.environment["GOMPEIFIELD_DATA_DIR"] = toolData.string();
  spec.environment["GOMPEIFIELD_LOG_LEVEL"] = "info";
  if (tlsEnabled) {
    // The hub's certificate, so the tool can verify the connection.
    spec.environment["GOMPEIFIELD_HUB_CA"] = tlsCertificate.string();
  }

  std::string error;
  auto process = platform::ChildProcess::spawn(
      spec,
      [this, id](platform::OutputStream stream, std::string line) {
        const bool out = stream == platform::OutputStream::kStdout;
        toolLog(id, out ? LogLevel::kInfo : LogLevel::kWarn,
                out ? LogSource::kStdout : LogSource::kStderr, std::move(line));
      },
      [this, id, launch](int code) {
        Event event{Event::Kind::kExited, id};
        event.launch = launch;
        event.code = code;
        post(std::move(event));
      },
      &error);

  if (!process) {
    tokens.revoke(id);
    toolLog(id, LogLevel::kError, LogSource::kHub, "can't start: " + error);
    execute(tool, tool.supervisor->onSpawnFailed(error));
    return;
  }
  tool.pid = process->pid();
  tool.process = std::move(process);
  toolLog(id, LogLevel::kInfo, LogSource::kHub, "started, pid " + std::to_string(tool.pid));
  execute(tool, tool.supervisor->onSpawned());
}

void Hub::Impl::handle(const Event& event) {
  if (event.kind == Event::Kind::kInstall) {
    install(event);
    return;
  }
  if (event.kind == Event::Kind::kRollback || event.kind == Event::Kind::kRemove) {
    LoopReply reply;
    const auto found = tools.find(event.toolId);
    if (found == tools.end()) {
      reply = {404, jsoncons::json::null(), "Not Found", "no tool '" + event.toolId + "'"};
    } else if (event.kind == Event::Kind::kRollback) {
      rollback(*found->second, "rolled back by request", &reply);
    } else {
      removeBundle(*found->second, reply);
    }
    event.reply->set_value(std::move(reply));
    return;
  }
  if (event.kind == Event::Kind::kFieldChanged) {
    nt.publishFieldVersion(field->version());
    for (auto& [id, tool] : tools) {
      if (tool->connection) {
        outbox.emplace_back(tool->connection, configureMessage(*tool));
      }
      execute(*tool, tool->supervisor->configChanged());
    }
    return;
  }

  const auto it = tools.find(event.toolId);
  if (it == tools.end()) {
    return;  // LCOV_EXCL_LINE: a race with the tool being removed
  }
  ToolRuntime& tool = *it->second;
  auto& sup = *tool.supervisor;
  const std::string& id = event.toolId;

  switch (event.kind) {
    case Event::Kind::kLifecycle: {
      const auto& action = event.action;
      // LCOV_EXCL_BR_LINE: the API already refused these, unless it was just before
      if (stopping && (action == "start" || action == "restart" || action == "enable")) {
        return;  // LCOV_EXCL_LINE: see above
      }
      const auto persistDisabled = [&](bool disabled) {
        jsoncons::json state(jsoncons::json_object_arg);
        state["disabled"] = disabled;
        std::string error;
        if (!util::writeFileAtomic(options.dataDir / "tools" / id / "state.json",
                                   state.to_string() + "\n", &error)) {
          log(LogLevel::kWarn, id + ": can't save disabled state: " + error);
        }
      };
      tool.pendingAutostart = false;
      if (action == "stop" || action == "disable") {
        tool.onProbation = false;  // stopped on purpose: nothing to judge
      }
      if (action == "start") {
        execute(tool, sup.start());
      } else if (action == "stop") {
        execute(tool, sup.stop());
      } else if (action == "restart") {
        execute(tool, sup.restart());
      } else if (action == "enable") {
        persistDisabled(false);
        execute(tool, sup.enable());
        // LCOV_EXCL_BR_LINE: the API only allows these five
      } else if (action == "disable") {
        persistDisabled(true);
        execute(tool, sup.disable());
      }
      return;
    }

    case Event::Kind::kExited: {
      if (event.launch != tool.launch) {
        return;  // LCOV_EXCL_LINE: a race with the next launch
      }
      toolLog(id, event.code == 0 ? LogLevel::kInfo : LogLevel::kWarn, LogSource::kHub,
              "process exited with code " + std::to_string(event.code));
      tokens.revoke(id);
      if (tool.connection) {
        // LCOV_EXCL_START: a race: mostly the exit closes the tool's channel first
        closeBox.emplace_back(tool.connection, "process exited");
        tool.connection.reset();
        // LCOV_EXCL_STOP
      }
      completeCalls(id);
      tool.pid = 0;
      tool.process.reset();  // joins the process's helper threads
      execute(tool, sup.onExited(event.code));
      return;
    }

    case Event::Kind::kRegister: {
      jsoncons::json registered(jsoncons::json_object_arg);
      registered["type"] = "registered";
      registered["heartbeat_interval_ms"] = sup.policy().heartbeatInterval.count();
      const auto state = sup.state();
      if (state == ToolState::kRegistering) {
        execute(tool, sup.onRegistered());
      } else if (!isUp(state)) {
        closeBox.emplace_back(event.connection, "the hub isn't expecting this tool to register (" +
                                                    std::string(supervisor::toString(state)) + ")");
        return;
      } else if (tool.connection && tool.connection != event.connection) {
        closeBox.emplace_back(tool.connection, "replaced by a new connection");
      }
      tool.connection = event.connection;
      tool.streams = event.streams;
      outbox.emplace_back(event.connection, std::move(registered));
      outbox.emplace_back(event.connection, configureMessage(tool));
      toolLog(id, LogLevel::kInfo, LogSource::kHub, "registered");
      return;
    }

    case Event::Kind::kHeartbeat:
      // LCOV_EXCL_BR_LINE: a race with the connection being replaced
      if (event.connection == tool.connection) {
        execute(tool, sup.onHeartbeat(event.status, event.reason));
      }
      return;

    case Event::Kind::kDisconnected:
      if (event.connection == tool.connection) {
        tool.connection.reset();
        completeCalls(id);
        // LCOV_EXCL_BR_LINE: a race with the process ending
        if (tool.process && tool.process->running()) {
          toolLog(id, LogLevel::kWarn, LogSource::kHub, "control channel closed");
        }
      }
      return;

    case Event::Kind::kConfigChanged:
      if (tool.connection) {
        outbox.emplace_back(tool.connection, configureMessage(tool));
      }
      execute(tool, sup.configChanged());
      return;

    // LCOV_EXCL_START: handled before the tool lookup
    case Event::Kind::kFieldChanged:
    case Event::Kind::kInstall:
    case Event::Kind::kRollback:
    case Event::Kind::kRemove:
      return;
      // LCOV_EXCL_STOP
  }
}

// --- Bundles: install, upgrade, rollback, remove ------------------------------
//
// All of this runs on the loop thread with stateMutex held. A new version
// never replaces a running one in place: the running process is stopped
// first (beginSwap), and the swap happens once it has exited (finishSwaps).

namespace {

std::shared_ptr<ToolConfigStore> openConfig(Hub::Impl& hub, const InstalledTool& tool) {
  const std::string& id = tool.manifest.id;
  auto store = std::make_shared<ToolConfigStore>(hub.options.dataDir / "tools" / id / "config.json",
                                                 tool.configSchema, tool.defaultConfig);
  if (auto warning = store->load(); !warning.empty()) {
    hub.log(LogLevel::kWarn, warning);
    hub.toolLog(id, LogLevel::kWarn, LogSource::kHub, warning);
  }
  return store;
}

// A config an upgrade set aside (config.json.invalid) comes back on a
// rollback, if the version rolled back to accepts it.
void restoreSetAsideConfig(Hub::Impl& hub, const InstalledTool& tool) {
  const fs::path file = hub.options.dataDir / "tools" / tool.manifest.id / "config.json";
  fs::path aside = file;
  aside += ".invalid";
  const auto text = util::readFile(aside);
  if (!text) {
    return;
  }
  try {
    const auto doc = jsoncons::json::parse(*text);
    if (!tool.configSchema.validate(doc.at("config")).empty()) {
      return;
    }
    std::int64_t version = doc.at("version").as<std::int64_t>();
    if (const auto current = util::readFile(file)) {
      version = std::max(
          version, jsoncons::json::parse(*current).get_value_or<std::int64_t>("version", version));
    }
    jsoncons::json restored(jsoncons::json_object_arg);
    restored["version"] = version + 1;
    restored["config"] = doc.at("config");
    std::string error;
    if (util::writeFileAtomic(file, restored.to_string() + "\n", &error)) {
      std::error_code ec;
      fs::remove(aside, ec);
      hub.toolLog(tool.manifest.id, LogLevel::kInfo, LogSource::kHub,
                  "restored the config that the upgrade had set aside");
    }
  } catch (const std::exception&) {
    // Leave it where it is.
  }
}

bool storedDisabled(Hub::Impl& hub, const std::string& id) {
  if (const auto state = util::readFile(hub.options.dataDir / "tools" / id / "state.json")) {
    try {
      return jsoncons::json::parse(*state).get_value_or<bool>("disabled", false);
    } catch (const std::exception&) {
      hub.log(LogLevel::kWarn, id + ": ignoring unreadable state.json");
    }
  }
  return false;
}

LoopReply conflict(std::string detail) {
  return {409, jsoncons::json::null(), "Conflict", std::move(detail)};
}

bool busy(const ToolRuntime& tool) { return tool.pending.has_value() || tool.removeWhenStopped; }

bool meantToRun(ToolState state) {
  return state != ToolState::kStopped && state != ToolState::kDisabled;
}

}  // namespace

supervisor::Policy Hub::Impl::policyFor(const manifest::Manifest& manifest) const {
  auto policy = supervisor::Policy::fromManifest(manifest);
  policy.heartbeatInterval = options.heartbeatInterval;
  if (options.backoffInitial) {
    policy.backoffInitial = *options.backoffInitial;
  }
  if (options.backoffMax) {
    policy.backoffMax = *options.backoffMax;
  }
  return policy;
}

void Hub::Impl::addTool(InstalledTool installed, ToolSource source, bool start) {
  const std::string id = installed.manifest.id;
  auto runtime = std::make_shared<ToolRuntime>(std::move(installed), source);
  runtime->supervisor =
      std::make_unique<supervisor::ToolSupervisor>(id, policyFor(runtime->tool->manifest), time);
  runtime->config = openConfig(*this, *runtime->tool);
  if (storedDisabled(*this, id)) {
    runtime->supervisor->disable();
  } else {
    runtime->pendingAutostart = start;
  }
  tools[id] = std::move(runtime);
}

void Hub::Impl::recomputeStartOrder() {
  std::vector<supervisor::DependencyNode> nodes;
  for (const auto& [id, tool] : tools) {
    nodes.push_back({id, tool->tool->manifest.dependsOn});
  }
  const auto order = supervisor::orderByDependencies(nodes);
  if (order.ok()) {
    startOrder = order.order;
    return;
  }
  log(LogLevel::kError, "tools not started automatically: " + order.describe());
  startOrder.clear();
  for (auto& [id, tool] : tools) {
    tool->pendingAutostart = false;
  }
}

std::optional<InstalledTool> Hub::Impl::folderCopy(const std::string& id) {
  auto scan = scanTools(folderDirs, loader, platform::platformName());
  for (auto& tool : scan.tools) {
    if (tool.manifest.id == id) {
      return std::move(tool);
    }
  }
  return std::nullopt;
}

void Hub::Impl::install(const Event& event) {
  BundleStore::Staged& staged = *event.staged;
  const std::string id = staged.tool.manifest.id;
  const std::string version = staged.tool.manifest.version;
  const auto found = tools.find(id);
  const auto refuse = [&](LoopReply reply) {
    bundles->discard(staged);
    event.reply->set_value(std::move(reply));
  };
  if (stopping) {
    // LCOV_EXCL_START: a race: the API already refuses these
    refuse(conflict("the hub is shutting down"));
    return;
    // LCOV_EXCL_STOP
  }
  if (found != tools.end() && busy(*found->second)) {
    refuse(conflict("an install, rollback or removal of '" + id + "' is still under way"));
    return;
  }
  std::string error;
  auto installed = bundles->commit(std::move(staged), loader, platform::platformName(), &error);
  if (!installed) {
    event.reply->set_value({500, jsoncons::json::null(), "Internal Server Error", error});
    return;
  }

  jsoncons::json body(jsoncons::json_object_arg);
  body["version"] = version;
  if (found == tools.end()) {
    addTool(std::move(*installed), ToolSource::kBundle, true);
    recomputeStartOrder();
    toolLog(id, LogLevel::kInfo, LogSource::kHub, "installed " + version + " from a bundle");
    log(LogLevel::kInfo, id + ": installed " + version + " from a bundle");
    body["replaces"] = jsoncons::json::null();
    body["tool"] = toolSummary(*tools.at(id));
    event.reply->set_value({202, std::move(body), {}, {}});
    return;
  }

  ToolRuntime& tool = *found->second;
  const std::string from = tool.tool->manifest.version;
  body["replaces"] = from;
  if (tool.source == ToolSource::kBundle && installed->dir == tool.tool->dir) {
    toolLog(id, LogLevel::kInfo, LogSource::kHub, "bundle " + version + " is already installed");
    body["tool"] = toolSummary(tool);
    event.reply->set_value({202, std::move(body), {}, {}});
    return;
  }
  const bool run = meantToRun(tool.supervisor->state());
  const std::string note =
      "upgrading from " + from +
      (tool.source == ToolSource::kFolder ? " (in " + tool.tool->dir.string() + ")"
                                          : std::string()) +
      " to the bundle's " + version;
  log(LogLevel::kInfo, id + ": " + note);
  tool.probationFrom = from;
  beginSwap(tool, {std::move(*installed), ToolSource::kBundle, run, run, note, false, false});
  body["tool"] = toolSummary(tool);
  event.reply->set_value({202, std::move(body), {}, {}});
}

void Hub::Impl::rollback(ToolRuntime& tool, const std::string& why, LoopReply* reply) {
  const std::string id = tool.tool->manifest.id;
  const bool automatic = reply == nullptr;
  const auto answer = [&](LoopReply r) {
    if (reply != nullptr) {
      *reply = std::move(r);
    } else if (r.status >= 400) {
      toolLog(id, LogLevel::kError, LogSource::kHub, "can't roll back: " + r.detail);
    }
  };
  if (busy(tool)) {
    answer(conflict("an install, rollback or removal of '" + id + "' is still under way"));
    return;
  }
  if (tool.source != ToolSource::kBundle) {
    answer(conflict("'" + id +
                    "' isn't an installed bundle, so there's no earlier version to go "
                    "back to"));
    return;
  }
  std::string error;
  std::optional<InstalledTool> target;
  ToolSource source = ToolSource::kBundle;
  bool removeBundle = false;
  const auto installed = bundles->versions(id);
  if (installed && installed->previous) {
    target = bundles->swap(id, loader, platform::platformName(), &error);
  } else if (auto folder = folderCopy(id)) {
    // The first bundle installed over a tools-dir copy: back to that copy.
    target = std::move(folder);
    source = ToolSource::kFolder;
    removeBundle = true;
  } else {
    error = "no previous version of '" + id + "' to go back to";
  }
  if (!target) {
    answer(conflict(error));
    return;
  }
  const std::string from = tool.tool->manifest.version;
  const std::string to = target->manifest.version;
  jsoncons::json record(jsoncons::json_object_arg);
  record["from"] = from;
  record["to"] = to;
  record["reason"] = why;
  record["automatic"] = automatic;
  record["time"] = util::nowRfc3339();
  tool.lastRollback = std::move(record);
  const std::string note = "rolling back from " + from + " to " + to + ": " + why;
  log(automatic ? LogLevel::kWarn : LogLevel::kInfo, id + ": " + note);
  toolLog(id, automatic ? LogLevel::kWarn : LogLevel::kInfo, LogSource::kHub, note);
  const bool run = automatic || meantToRun(tool.supervisor->state());
  beginSwap(tool, {std::move(*target), source, run, false, note, true, removeBundle});
  answer({202, toolSummary(tool), {}, {}});
}

void Hub::Impl::removeBundle(ToolRuntime& tool, LoopReply& reply) {
  const std::string id = tool.tool->manifest.id;
  if (busy(tool)) {
    reply = conflict("an install, rollback or removal of '" + id + "' is still under way");
    return;
  }
  if (tool.source != ToolSource::kBundle) {
    reply = conflict("'" + id + "' isn't an installed bundle; it comes from " +
                     tool.tool->dir.string() + ", so remove it there");
    return;
  }
  if (auto folder = folderCopy(id)) {
    const std::string note = "removing the bundle; " + folder->dir.string() + " (" +
                             folder->manifest.version + ") takes over";
    log(LogLevel::kInfo, id + ": " + note);
    beginSwap(tool, {std::move(*folder), ToolSource::kFolder, meantToRun(tool.supervisor->state()),
                     false, note, false, true});
    reply = {202, toolSummary(tool), {}, {}};
    return;
  }
  log(LogLevel::kInfo, id + ": removing the bundle");
  toolLog(id, LogLevel::kInfo, LogSource::kHub, "removing the bundle");
  tool.onProbation = false;
  tool.pendingAutostart = false;
  tool.removeWhenStopped = true;
  execute(tool, tool.supervisor->stop());
  reply = {204, jsoncons::json::null(), {}, {}};
}

void Hub::Impl::beginSwap(ToolRuntime& tool, ToolRuntime::PendingSwap swap) {
  tool.onProbation = false;
  tool.probationUntil.reset();
  tool.pendingAutostart = false;
  tool.pending = std::move(swap);
  // LCOV_EXCL_BR_LINE: a race with the process ending
  if (!tool.process && !tool.supervisor->processAlive()) {
    applySwap(tool);
    return;
  }
  toolLog(tool.tool->manifest.id, LogLevel::kInfo, LogSource::kHub,
          tool.pending->note + "; stopping the running version first");
  execute(tool, tool.supervisor->stop());
}

void Hub::Impl::applySwap(ToolRuntime& tool) {
  auto swap = std::move(*tool.pending);
  tool.pending.reset();
  const std::string id = swap.tool.manifest.id;
  // Only a disable someone asked for (saved in state.json) carries over; one
  // from a crash loop belongs to the version being replaced.
  const bool disabled = storedDisabled(*this, id);
  if (swap.restoreConfig) {
    restoreSetAsideConfig(*this, swap.tool);
  }
  tool.tool = std::make_shared<const InstalledTool>(std::move(swap.tool));
  tool.source = swap.source;
  tool.config = openConfig(*this, *tool.tool);
  tool.supervisor =
      std::make_unique<supervisor::ToolSupervisor>(id, policyFor(tool.tool->manifest), time);
  tool.streams.clear();
  tool.publishedState.clear();  // announce the new version, even in the same state
  if (disabled) {
    tool.supervisor->disable();
  }
  if (swap.removeBundle) {
    std::string error;
    if (!bundles->remove(id, &error)) {
      log(LogLevel::kWarn, id + ": " + error);  // LCOV_EXCL_LINE: see SaysWhyItCantRemove
    }
  }
  toolLog(id, LogLevel::kInfo, LogSource::kHub,
          "now at " + tool.tool->manifest.version + " (" + tool.tool->dir.string() + ")");
  recomputeStartOrder();
  if (swap.start && !disabled) {
    execute(tool, tool.supervisor->start());
    tool.onProbation = swap.probation;
  }
}

void Hub::Impl::finishSwaps() {
  std::vector<std::string> removed;
  for (auto& [id, tool] : tools) {
    // LCOV_EXCL_BR_LINE: a race with the process ending
    const bool idle = !tool->process && !tool->supervisor->processAlive();
    if (!idle) {
      continue;
    }
    if (tool->pending) {
      applySwap(*tool);
    } else if (tool->removeWhenStopped) {
      removed.push_back(id);
    }
  }
  for (const auto& id : removed) {
    tools.erase(id);
    std::string error;
    if (!bundles->remove(id, &error)) {
      log(LogLevel::kWarn, id + ": " + error);  // LCOV_EXCL_LINE: see SaysWhyItCantRemove
    }
    toolLog(id, LogLevel::kInfo, LogSource::kHub, "removed");
    log(LogLevel::kInfo, id + ": removed");
    broadcast("tool.removed", id, jsoncons::json(jsoncons::json_object_arg));
  }
  if (!removed.empty()) {
    recomputeStartOrder();
  }
}

void Hub::Impl::watchProbation() {
  const auto now = std::chrono::steady_clock::now();
  for (auto& [id, tool] : tools) {
    if (!tool->onProbation) {
      continue;
    }
    const auto state = tool->supervisor->state();
    if (isUp(state)) {
      if (!tool->probationUntil) {
        tool->probationUntil = now + options.probation;
      } else if (now >= *tool->probationUntil) {
        tool->onProbation = false;
        toolLog(id, LogLevel::kInfo, LogSource::kHub,
                "upgrade to " + tool->tool->manifest.version + " kept: it stayed up");
      }
      continue;
    }
    if (state == ToolState::kCrashed || state == ToolState::kConfigError ||
        // LCOV_EXCL_BR_LINE: a crash is seen here before the crash loop ends
        state == ToolState::kDisabled) {
      tool->onProbation = false;
      const std::string reason = tool->supervisor->reason();
      rollback(*tool,
               "version " + tool->tool->manifest.version + " " +
                   std::string(supervisor::toString(state)) +
                   // LCOV_EXCL_BR_LINE: these states always have one
                   (reason.empty() ? std::string() : " (" + reason + ")") + " after the upgrade",
               nullptr);
    }
  }
}

void Hub::Impl::runAutostart() {
  if (stopping) {
    return;
  }
  for (const auto& id : startOrder) {
    const auto found = tools.find(id);
    if (found == tools.end()) {
      continue;  // LCOV_EXCL_LINE: the order is made from the tools there are
    }
    auto& tool = *found->second;
    if (!tool.pendingAutostart) {
      continue;
    }
    bool ready = true;
    for (const auto& dep : tool.tool->manifest.dependsOn) {
      const auto it = tools.find(dep);
      if (it == tools.end() || !isUp(it->second->supervisor->state())) {
        ready = false;
        break;
      }
    }
    if (ready) {
      tool.pendingAutostart = false;
      execute(tool, tool.supervisor->start());
    }
  }
}

void Hub::Impl::publishChanges() {
  for (auto& [id, tool] : tools) {
    const std::string state(supervisor::toString(tool->supervisor->state()));
    const std::string& reason = tool->supervisor->reason();
    if (state == tool->publishedState && reason == tool->publishedReason) {
      continue;
    }
    tool->publishedState = state;
    tool->publishedReason = reason;
    nt.publishToolState(id, state, reason);
    log(LogLevel::kInfo, id + ": " + state + (reason.empty() ? "" : " (" + reason + ")"));
    broadcast("tool.state", id, toolSummary(*tool));
  }
}

namespace {

// One pass of the loop: wait for events (at most one period), handle them,
// run timeouts, then send what was decided outside the state lock.
void iterate(Hub::Impl& hub) {
  std::deque<Event> events;
  {
    std::unique_lock<std::mutex> lock(hub.queueMutex);
    hub.queueCv.wait_for(lock, kLoopPeriod, [&] {
      return !hub.queue.empty() || (hub.stopRequested && !hub.stopping);
    });
    events.swap(hub.queue);
  }
  std::vector<std::pair<std::shared_ptr<Connection>, jsoncons::json>> sends;
  std::vector<std::pair<std::shared_ptr<Connection>, std::string>> closes;
  {
    const std::lock_guard<std::mutex> lock(hub.stateMutex);
    for (const auto& event : events) {
      hub.handle(event);
    }
    for (auto& [id, tool] : hub.tools) {
      hub.execute(*tool, tool->supervisor->tick());
    }
    hub.finishSwaps();
    hub.watchProbation();
    hub.runAutostart();
    hub.publishChanges();
    sends.swap(hub.outbox);
    closes.swap(hub.closeBox);
  }
  for (auto& [connection, message] : sends) {
    connection->send(message);
  }
  for (auto& [connection, reason] : closes) {
    connection->close(reason);
  }
}

}  // namespace

void Hub::Impl::stopAllInOrder() {
  std::vector<std::string> order;
  {
    const std::lock_guard<std::mutex> lock(stateMutex);
    order = startOrder;
    if (order.empty()) {
      for (const auto& [id, tool] : tools) {
        order.push_back(id);
      }
    }
  }
  // Dependents first: the reverse of the start order.
  for (auto it = order.rbegin(); it != order.rend(); ++it) {
    supervisor::Duration timeout{0};
    {
      const std::lock_guard<std::mutex> lock(stateMutex);
      const auto found = tools.find(*it);
      if (found == tools.end()) {
        continue;  // LCOV_EXCL_LINE: a race with the tool being removed
      }
      auto& tool = *found->second;
      tool.pendingAutostart = false;
      timeout = tool.supervisor->policy().shutdownTimeout;
      execute(tool, tool.supervisor->stop());
    }
    // The supervisor kills it at the shutdown deadline; the extra second
    // is for the exit to be noticed.
    // LCOV_EXCL_LINE: it runs, but Clang loses count after the block above
    const auto deadline = std::chrono::steady_clock::now() + timeout + std::chrono::seconds(2);
    // LCOV_EXCL_BR_LINE: needs a process that survives being killed
    while (std::chrono::steady_clock::now() < deadline) {
      {
        const std::lock_guard<std::mutex> lock(stateMutex);
        const auto found = tools.find(*it);
        if (found == tools.end() ||
            // LCOV_EXCL_BR_LINE: a race with the process ending
            (!found->second->process && !found->second->supervisor->processAlive())) {
          break;
        }
      }
      iterate(*this);
    }
  }
  // Anything still alive (e.g. it ignored the kill) ends with the hub's job/group.
  const std::lock_guard<std::mutex> lock(stateMutex);
  for (auto& [id, tool] : tools) {
    if (tool->process) {
      tool->process->kill();  // LCOV_EXCL_LINE: needs a process that survives being killed
    }
  }
}

int Hub::Impl::run() {
  std::error_code ec;
  fs::create_directories(options.dataDir / "tools", ec);
  if (ec) {
    log(LogLevel::kError,
        "can't create data dir " + options.dataDir.string() + ": " + ec.message());
    return 1;
  }
  std::vector<fs::path> toolsDirs;
  std::string toolsList;
  for (const auto& dir : options.toolsDirs) {
    if (fs::is_directory(dir, ec)) {
      toolsDirs.push_back(dir);
      toolsList += (toolsList.empty() ? "" : ", ") + dir.string();
    }
  }
  log(LogLevel::kInfo, std::string("gompeifieldd ") + kVersion + " starting; tools " +
                           (toolsList.empty() ? std::string("(none)") : toolsList) + ", data " +
                           options.dataDir.string());
  for (const auto& dir : options.toolsDirs) {
    if (!fs::is_directory(dir, ec)) {
      log(LogLevel::kInfo, "no tools dir " + dir.string() + " (skipped)");
    }
  }

  field = std::make_unique<FieldConfigStore>(options.dataDir / "field.json");
  if (auto warning = field->load(); !warning.empty()) {
    log(LogLevel::kWarn, warning);
  }
  logs = std::make_unique<LogStore>(options.dataDir / "tools");

  folderDirs = toolsDirs;
  bundles = std::make_unique<BundleStore>(options.bundlesDir.empty() ? options.dataDir / "bundles"
                                                                     : options.bundlesDir);
  auto scan = scanTools(toolsDirs, loader, platform::platformName());
  for (const auto& error : scan.errors) {
    log(LogLevel::kError, error);
  }
  auto installed = bundles->scan(loader, platform::platformName());
  for (const auto& error : installed.errors) {
    log(LogLevel::kError, error);
  }

  {
    const std::lock_guard<std::mutex> lock(stateMutex);
    // An installed bundle overrides a tool of the same id in a tools dir.
    for (auto& tool : installed.tools) {
      const std::string id = tool.manifest.id;
      for (const auto& folder : scan.tools) {
        if (folder.manifest.id == id) {
          log(LogLevel::kInfo, id + ": the installed bundle (" + tool.manifest.version +
                                   ") overrides " + folder.dir.string() + " (" +
                                   folder.manifest.version + ")");
        }
      }
      addTool(std::move(tool), ToolSource::kBundle, options.autostart);
    }
    for (auto& tool : scan.tools) {
      if (tools.find(tool.manifest.id) == tools.end()) {
        addTool(std::move(tool), ToolSource::kFolder, options.autostart);
      }
    }
    recomputeStartOrder();
    log(LogLevel::kInfo, std::to_string(tools.size()) + " tool(s) installed");
  }

  startEventSender();
  if (options.tls) {
#ifdef GOMPEIFIELD_HAS_TLS
    const auto material = options.tlsCert.empty()
                              ? tls::loadOrCreate(options.dataDir / "tls", "GompeiField hub",
                                                  tls::defaultSubjectNames(options.bindAddress))
                              : tls::loadExisting(options.tlsCert, options.tlsKey);
    if (!material.ok()) {
      log(LogLevel::kError, "TLS: " + material.error);
      return 1;
    }
    if (material.generated) {
      log(LogLevel::kInfo, "made a self-signed certificate: " + material.certificate.string());
    }
    log(LogLevel::kInfo, "TLS certificate SHA-256 fingerprint " + material.fingerprint);
    if (material.daysLeft < 30) {
      log(LogLevel::kWarn,
          "TLS certificate " + material.certificate.string() +
              (material.daysLeft < 0
                   ? " has expired"
                   : " expires in " + std::to_string(material.daysLeft) + " days"));
    }
    auto tlsServer = std::make_unique<httplib::SSLServer>(material.certificate.string().c_str(),
                                                          material.privateKey.string().c_str());
    if (!tlsServer->is_valid()) {
      // LCOV_EXCL_START: both files were already checked
      log(LogLevel::kError, "TLS: OpenSSL rejected " + material.certificate.string());
      return 1;
      // LCOV_EXCL_STOP
    }
    server = std::move(tlsServer);
    tlsEnabled = true;
    tlsFingerprint = material.fingerprint;
    tlsCertificate = material.certificate;
#else
    log(LogLevel::kWarn, "this build has no TLS (GOMPEIFIELD_TLS=OFF); serving plain HTTP");
#endif
  }
  if (!server) {
    server = std::make_unique<httplib::Server>();
  }
  setUpRoutes();
  if (options.httpPort == 0) {
    httpPort = server->bind_to_any_port(options.bindAddress);
  } else if (server->bind_to_port(options.bindAddress, options.httpPort)) {
    httpPort = options.httpPort;
  }
  if (httpPort <= 0) {
    log(LogLevel::kError,
        "can't listen on " + options.bindAddress + ":" + std::to_string(options.httpPort));
    return 1;
  }
  if (!tcpPortFree(options.bindAddress, options.ntPort)) {
    log(LogLevel::kError, "NT4 port " + std::to_string(options.ntPort) + " is already in use");
    stopEventSender();
    return 1;
  }
  serverThread = std::thread([this] { server->listen_after_bind(); });
  const std::string host = loopbackFor(options.bindAddress);
  hubUrl = std::string(tlsEnabled ? "https://" : "http://") + host + ":" + std::to_string(httpPort);
  ntServer = host + ":" + std::to_string(options.ntPort);

  nt.startServer(options.bindAddress == "0.0.0.0" ? "" : options.bindAddress, options.ntPort,
                 options.dataDir / "networktables.json");
  nt.publishHubVersion(kVersion);
  nt.publishFieldVersion(field->version());

  if (options.mdns) {
    // LCOV_EXCL_START: would announce the test hub on the real network
    if (nt.announce("GompeiField hub", httpPort,
                    {{"version", kVersion},
                     {"api", "/api/v1"},
                     {"nt_port", std::to_string(options.ntPort)},
                     {"tls", tlsEnabled ? "1" : "0"},
                     {"fp", tlsFingerprint}})) {
      log(LogLevel::kInfo, "announcing _gompeifield._tcp over mDNS");
    } else {
      log(LogLevel::kWarn, "mDNS isn't available here (on Linux it needs avahi-daemon)");
    }
    // LCOV_EXCL_STOP
  }

  log(LogLevel::kInfo, "control API on " + options.bindAddress + ":" + std::to_string(httpPort) +
                           ", NT4 on port " + std::to_string(options.ntPort));
  if (!options.readyFile.empty()) {
    jsoncons::json ready(jsoncons::json_object_arg);
    ready["http_port"] = httpPort;
    ready["nt_port"] = options.ntPort;
    ready["pid"] = platform::currentProcessId();
    ready["version"] = kVersion;
    ready["scheme"] = tlsEnabled ? "https" : "http";
    ready["tls_fingerprint"] = tlsFingerprint;
    std::string error;
    if (!util::writeFileAtomic(options.readyFile, ready.to_string() + "\n", &error)) {
      log(LogLevel::kWarn, "can't write ready file: " + error);
    }
  }

  // LCOV_EXCL_BR_LINE: main() always sets it on Linux
  if (options.onReady) {
    options.onReady();
  }

  while (!stopRequested) {
    iterate(*this);
    if (!options.stopFile.empty() && fs::exists(options.stopFile, ec)) {
      log(LogLevel::kInfo, "stop file found");
      fs::remove(options.stopFile, ec);
      stopRequested = true;
    }
  }

  log(LogLevel::kInfo, "stopping tools");
  if (options.onStopping) {
    options.onStopping();
  }
  stopping = true;
  stopAllInOrder();
  toolsStopped = true;
  server->stop();
  serverThread.join();
  if (const auto file = nt.stopRecording()) {
    log(LogLevel::kInfo, "recording saved to " + file->string());
  }
  stopEventSender();
  nt.stopServer();
  if (!options.readyFile.empty()) {
    fs::remove(options.readyFile, ec);
  }
  log(LogLevel::kInfo, "stopped");
  return 0;
}

Hub::Hub(HubOptions options) : impl_(std::make_unique<Impl>(std::move(options))) {}
Hub::~Hub() = default;

int Hub::run() { return impl_->run(); }

void Hub::requestStop() noexcept { impl_->stopRequested = true; }

}  // namespace gompeifield::hub
