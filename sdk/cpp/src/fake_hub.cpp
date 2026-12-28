#include "gompeifield/sdk/testing/fake_hub.hpp"

#include <httplib.h>

#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>

#include "gompeifield/sdk/manifest.hpp"
#include "gompeifield/util/crypto.hpp"
#include "gompeifield/util/files.hpp"

namespace gompeifield::sdk::testing {

namespace fs = std::filesystem;

bool waitUntil(const std::function<bool()>& condition, std::chrono::milliseconds timeout) {
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (std::chrono::steady_clock::now() < deadline) {
    if (condition()) {
      return true;
    }
    std::this_thread::sleep_for(10ms);
  }
  return condition();
}

namespace {

json object() { return json(jsoncons::json_object_arg); }

json defaultField() {
  return json::parse(R"({
    "version": 1,
    "field": {"season": 2026, "tag_layout": {"builtin": "2026-rebuilt-welded"}},
    "teams": []
  })");
}

bool isOneOf(const std::string& value, std::initializer_list<const char*> options) {
  for (const char* option : options) {
    if (value == option) {
      return true;
    }
  }
  return false;
}

// A TCP port nobody is listening on right now (for the NT4 server).
int freePort() {
  httplib::Server probe;
  const int port = probe.bind_to_any_port("127.0.0.1");
  // Listen briefly so the socket is closed through the normal path.
  std::thread t([&] { probe.listen_after_bind(); });
  probe.wait_until_ready();
  probe.stop();
  t.join();
  return port;
}

}  // namespace

struct FakeHub::Impl {
  FakeHubOptions options;
  ManifestInfo manifest;
  std::string token = util::randomToken(16);
  fs::path dataDir;
  bool ownsDataDir = false;

  httplib::Server server;
  std::thread serverThread;
  int port = 0;
  nt::NetworkTableInstance ntServer;
  unsigned int ntPort = 0;

  mutable std::mutex mutex;
  std::condition_variable cv;
  httplib::ws::WebSocket* ws = nullptr;  // the tool's channel, while connected
  bool registered = false;
  bool stopping = false;
  json config;
  json field;
  std::int64_t version = 1;
  std::vector<Heartbeat> heartbeats;
  std::vector<LogEntry> logs;
  std::vector<std::string> problems;
  std::map<std::string, std::optional<ActionReply>> calls;
  std::uint64_t nextCall = 1;

  void problem(const std::string& what) { problems.push_back(what); }

  // LCOV_EXCL_BR_LINE: a race with the tool leaving
  bool sendLocked(const json& message) { return ws != nullptr && ws->send(message.to_string()); }

  json configureMessage() const {
    json message = object();
    message["type"] = "configure";
    json versioned = object();
    versioned["version"] = version;
    versioned["config"] = config;
    message["config"] = std::move(versioned);
    message["field"] = field;
    return message;
  }

  void handleMessage(const json& message) {
    const auto type = message.get_value_or<std::string>("type", "");
    if (type == "register") {
      if (registered) {
        problem("registered twice");
        return;
      }
      for (const char* key : {"tool_id", "manifest_sha256", "sdk_version"}) {
        if (!message.contains(key) || !message[key].is_string()) {
          problem(std::string("register without a string ") + key);
        }
      }
      if (!message.contains("pid") || !message["pid"].is_number()) {
        problem("register without an integer pid");
      }
      if (message.get_value_or<std::string>("tool_id", "") != manifest.id) {
        problem("register with tool_id '" + message.get_value_or<std::string>("tool_id", "") +
                "' (the hub would close the channel)");
        ws->close(httplib::ws::CloseStatus::PolicyViolation, "tool_id doesn't match");
        return;
      }
      if (message.get_value_or<std::string>("manifest_sha256", "") != manifest.sha256) {
        problem("register with a manifest_sha256 that doesn't match the manifest");
        ws->close(httplib::ws::CloseStatus::PolicyViolation, "manifest_sha256 doesn't match");
        return;
      }
      if (message.get_value_or<std::string>("sdk_version", "") != "1") {
        problem("register with an unsupported sdk_version");
      }
      registered = true;
      json reply = object();
      reply["type"] = "registered";
      reply["heartbeat_interval_ms"] = options.heartbeatInterval.count();
      sendLocked(reply);
      sendLocked(configureMessage());
      cv.notify_all();
      return;
    }
    if (!registered) {
      problem("sent '" + type + "' before register (the hub would close the channel)");
      ws->close(httplib::ws::CloseStatus::PolicyViolation, "send register first");
      return;
    }
    if (type == "heartbeat") {
      const auto status = message.get_value_or<std::string>("status", "");
      if (!isOneOf(status, {"ok", "degraded", "error"})) {
        problem("heartbeat with status '" + status + "'");
      }
      heartbeats.push_back({status, message.get_value_or<std::string>("reason", "")});
    } else if (type == "log") {
      const auto level = message.get_value_or<std::string>("level", "");
      if (!isOneOf(level, {"debug", "info", "warn", "error"})) {
        problem("log with level '" + level + "'");
      }
      if (!message.contains("message") || !message["message"].is_string()) {
        problem("log without a string message");
      }
      if (message.contains("fields") && !message["fields"].is_object()) {
        problem("log fields that aren't an object");
      }
      logs.push_back({level, message.get_value_or<std::string>("message", ""),
                      message.contains("fields") ? message["fields"] : json::null()});
    } else if (type == "action.result") {
      const auto callId = message.get_value_or<std::string>("call_id", "");
      const auto it = calls.find(callId);
      // LCOV_EXCL_BR_LINE: a second answer is a race with callAction()
      if (it == calls.end() || it->second) {
        problem("action.result for unknown call '" + callId + "'");
        return;
      }
      if (!message.contains("result") || !message["result"].is_object() ||
          !message["result"].contains("ok") || !message["result"]["ok"].is_bool()) {
        problem("action.result without result.ok");
        it->second = ActionReply{};
      } else {
        const auto& result = message["result"];
        if (result.contains("data") && !result["data"].is_object()) {
          problem("action.result data that isn't an object");
        }
        it->second =
            ActionReply{result["ok"].as<bool>(), result.get_value_or<std::string>("message", ""),
                        result.contains("data") ? result["data"] : object()};
      }
    } else {
      problem("message of unknown type '" + type + "'");
    }
    cv.notify_all();
  }

  void serve(const httplib::Request& req, httplib::ws::WebSocket& socket) {
    if (req.get_header_value("Authorization") != "Bearer " + token) {
      socket.close(httplib::ws::CloseStatus::PolicyViolation, "bad token");
      return;
    }
    {
      const std::lock_guard<std::mutex> lock(mutex);
      if (ws != nullptr) {
        problem("a second control channel while one is open");
        socket.close(httplib::ws::CloseStatus::PolicyViolation, "already connected");
        return;
      }
      ws = &socket;
      registered = false;
    }
    // LCOV_EXCL_LINE: it runs, but Clang loses count after the block above
    socket.set_read_timeout(0, 100'000);
    std::string text;
    while (true) {
      const auto result = socket.read(text);
      if (result == httplib::ws::ReadResult::Timeout) {
        const std::lock_guard<std::mutex> lock(mutex);
        // LCOV_EXCL_BR_LINE: the server closes the connection first, nearly always
        if (stopping) {
          break;  // LCOV_EXCL_LINE: see above
        }
        continue;
      }
      if (result != httplib::ws::ReadResult::Text) {
        if (result == httplib::ws::ReadResult::Binary) {
          const std::lock_guard<std::mutex> lock(mutex);
          problem("sent a binary message");
          continue;
        }
        break;
      }
      const std::lock_guard<std::mutex> lock(mutex);
      json message;
      try {
        message = json::parse(text);
      } catch (const std::exception&) {
        problem("sent a message that isn't JSON");
        continue;
      }
      if (!message.is_object()) {
        problem("sent a JSON message that isn't an object");
        continue;
      }
      handleMessage(message);
    }
    const std::lock_guard<std::mutex> lock(mutex);
    ws = nullptr;
    cv.notify_all();
  }
};

FakeHub::FakeHub(FakeHubOptions options) : impl_(std::make_unique<Impl>()) {
  auto& d = *impl_;
  d.options = std::move(options);
  d.manifest = ManifestInfo::load(d.options.manifest);
  if (d.options.config) {
    d.config = *d.options.config;
  } else if (const auto text =
                 util::readFile(d.options.manifest.parent_path() / "config.default.json")) {
    d.config = json::parse(*text);
  } else {
    d.config = object();
  }
  d.field = d.options.field.value_or(defaultField());
  if (d.options.dataDir.empty()) {
    d.dataDir = fs::temp_directory_path() / ("gf-fake-hub-" + util::randomToken(6));
    d.ownsDataDir = true;
  } else {
    d.dataDir = d.options.dataDir;
  }
  fs::create_directories(d.dataDir);

  d.server.WebSocket("/api/v1/ws", [&d](const httplib::Request& req, httplib::ws::WebSocket& ws) {
    d.serve(req, ws);
  });
  d.port = d.server.bind_to_any_port("127.0.0.1");
  d.serverThread = std::thread([&d] { d.server.listen_after_bind(); });
  d.server.wait_until_ready();

  d.ntPort = static_cast<unsigned int>(freePort());
  d.ntServer = nt::NetworkTableInstance::Create();
  d.ntServer.StartServer("", "127.0.0.1", 0, d.ntPort);
}

FakeHub::~FakeHub() {
  auto& d = *impl_;
  {
    const std::lock_guard<std::mutex> lock(d.mutex);
    d.stopping = true;
  }
  d.server.stop();
  // LCOV_EXCL_BR_LINE: the constructor started it
  if (d.serverThread.joinable()) {
    d.serverThread.join();
  }
  d.ntServer.StopServer();
  nt::NetworkTableInstance::Destroy(d.ntServer);
  if (d.ownsDataDir) {
    std::error_code ec;
    fs::remove_all(d.dataDir, ec);
  }
}

Environment FakeHub::environment() const {
  Environment env;
  env.hubUrl = "http://127.0.0.1:" + std::to_string(impl_->port);
  env.toolId = impl_->manifest.id;
  env.token = impl_->token;
  env.ntHost = "127.0.0.1";
  env.ntPort = impl_->ntPort;
  env.dataDir = impl_->dataDir;
  env.logLevel = impl_->options.logLevel;
  return env;
}

const fs::path& FakeHub::manifestPath() const { return impl_->options.manifest; }
nt::NetworkTableInstance FakeHub::nt() const { return impl_->ntServer; }

bool FakeHub::waitForRegistration(std::chrono::milliseconds timeout) {
  std::unique_lock<std::mutex> lock(impl_->mutex);
  return impl_->cv.wait_for(lock, timeout, [&] { return impl_->registered; });
}

bool FakeHub::waitForDisconnect(std::chrono::milliseconds timeout) {
  std::unique_lock<std::mutex> lock(impl_->mutex);
  return impl_->cv.wait_for(lock, timeout, [&] { return impl_->ws == nullptr; });
}

bool FakeHub::connected() const {
  const std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->ws != nullptr;
}

void FakeHub::setConfig(json config) {
  const std::lock_guard<std::mutex> lock(impl_->mutex);
  impl_->config = std::move(config);
  ++impl_->version;
  if (impl_->registered) {
    impl_->sendLocked(impl_->configureMessage());
  }
}

void FakeHub::setField(json field) {
  const std::lock_guard<std::mutex> lock(impl_->mutex);
  impl_->field = std::move(field);
  if (impl_->registered) {
    impl_->sendLocked(impl_->configureMessage());
  }
}

std::int64_t FakeHub::configVersion() const {
  const std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->version;
}

std::optional<ActionReply> FakeHub::callAction(const std::string& action, json params,
                                               std::chrono::milliseconds timeout) {
  std::unique_lock<std::mutex> lock(impl_->mutex);
  if (!impl_->registered || impl_->ws == nullptr) {
    return std::nullopt;
  }
  const auto callId = "call-" + std::to_string(impl_->nextCall++);
  impl_->calls[callId] = std::nullopt;
  json message = object();
  message["type"] = "action.call";
  message["call_id"] = callId;
  message["action"] = action;
  message["params"] = std::move(params);
  impl_->sendLocked(message);
  impl_->cv.wait_for(lock, timeout, [&] { return impl_->calls[callId].has_value(); });
  return impl_->calls[callId];
}

void FakeHub::shutdown(std::chrono::milliseconds deadline) {
  const std::lock_guard<std::mutex> lock(impl_->mutex);
  json message = object();
  message["type"] = "shutdown";
  message["deadline_ms"] = deadline.count();
  impl_->sendLocked(message);
}

std::vector<Heartbeat> FakeHub::heartbeats() const {
  const std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->heartbeats;
}

std::vector<LogEntry> FakeHub::logs() const {
  const std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->logs;
}

bool FakeHub::waitForLog(const std::string& substring, std::chrono::milliseconds timeout) {
  std::unique_lock<std::mutex> lock(impl_->mutex);
  return impl_->cv.wait_for(lock, timeout, [&] {
    for (const auto& line : impl_->logs) {
      if (line.message.find(substring) != std::string::npos) {
        return true;
      }
    }
    return false;
  });
}

bool FakeHub::waitForHeartbeat(const std::string& status, std::chrono::milliseconds timeout) {
  std::unique_lock<std::mutex> lock(impl_->mutex);
  const auto start = impl_->heartbeats.size();
  return impl_->cv.wait_for(lock, timeout, [&] {
    for (auto i = start; i < impl_->heartbeats.size(); ++i) {
      if (impl_->heartbeats[i].status == status) {
        return true;
      }
    }
    return false;
  });
}

std::vector<std::string> FakeHub::problems() const {
  const std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->problems;
}

}  // namespace gompeifield::sdk::testing
