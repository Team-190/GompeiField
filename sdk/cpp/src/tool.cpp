#include "gompeifield/sdk/tool.hpp"

#include <httplib.h>

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include "gompeifield/sdk/manifest.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace gompeifield::sdk {

using Clock = std::chrono::steady_clock;

namespace {

long currentPid() {
#ifdef _WIN32
  return static_cast<long>(GetCurrentProcessId());
#else
  return static_cast<long>(::getpid());
#endif
}

const char* healthName(Health health) {
  switch (health) {
    case Health::kOk:
      return "ok";
    case Health::kDegraded:
      return "degraded";
    case Health::kError:
      return "error";
  }
  return "ok";  // LCOV_EXCL_LINE: all three are above
}

json object() { return json(jsoncons::json_object_arg); }

}  // namespace

// One thread that runs every tool callback: queued tasks first, then periodic
// work that's due.
class Worker {
 public:
  ~Worker() { stop(); }

  void start() {
    thread_ = std::thread([this] { loop(); });
  }

  void post(std::function<void()> task) {
    {
      const std::lock_guard<std::mutex> lock(mutex_);
      if (stopping_) {
        return;  // LCOV_EXCL_LINE: a guard, nothing posts after stop()
      }
      tasks_.push_back(std::move(task));
    }
    // LCOV_EXCL_LINE: it runs, but Clang loses count after the block above
    cv_.notify_all();
  }

  void add(const std::shared_ptr<Tool::Periodic::State>& periodic);

  void setPeriodicActive(bool active) {
    {
      const std::lock_guard<std::mutex> lock(mutex_);
      if (active && !periodicActive_) {
        firstTick_ = true;
      }
      periodicActive_ = active;
    }
    cv_.notify_all();
  }

  // Runs what's queued (nothing more is accepted), then ends the thread.
  void stop() {
    {
      const std::lock_guard<std::mutex> lock(mutex_);
      stopping_ = true;
      periodicActive_ = false;
    }
    cv_.notify_all();
    // LCOV_EXCL_BR_LINE: a guard, no callback destroys the worker
    if (thread_.joinable() && thread_.get_id() != std::this_thread::get_id()) {
      thread_.join();
    }
  }

  void wake() { cv_.notify_all(); }
  std::mutex& mutex() { return mutex_; }

 private:
  void loop();

  std::mutex mutex_;
  std::condition_variable cv_;
  std::deque<std::function<void()>> tasks_;
  std::vector<std::shared_ptr<Tool::Periodic::State>> periodic_;
  bool periodicActive_ = false;
  bool firstTick_ = false;
  bool stopping_ = false;
  std::thread thread_;
};

struct Tool::Periodic::State {
  std::weak_ptr<Worker> worker;
  std::chrono::nanoseconds period;
  Clock::time_point last;
  std::function<void()> work;
};

void Tool::Periodic::setPeriod(std::chrono::nanoseconds period) {
  if (!state_ || period.count() <= 0) {
    return;
  }
  if (const auto worker = state_->worker.lock()) {
    {
      const std::lock_guard<std::mutex> lock(worker->mutex());
      state_->period = period;
    }
    worker->wake();
  }
}

void Worker::add(const std::shared_ptr<Tool::Periodic::State>& periodic) {
  {
    const std::lock_guard<std::mutex> lock(mutex_);
    periodic->last = Clock::now() - periodic->period;
    periodic_.push_back(periodic);
  }
  cv_.notify_all();
}

void Worker::loop() {
  std::unique_lock<std::mutex> lock(mutex_);
  while (true) {
    if (!tasks_.empty()) {
      auto task = std::move(tasks_.front());
      tasks_.pop_front();
      lock.unlock();
      task();
      lock.lock();
      continue;
    }
    if (stopping_) {
      return;
    }
    const auto now = Clock::now();
    if (periodicActive_ && firstTick_) {
      // Periodic work starts right after the first configure.
      for (auto& p : periodic_) {
        p->last = now - p->period;
      }
      firstTick_ = false;
    }
    std::optional<Clock::time_point> next;
    std::function<void()> due;
    if (periodicActive_) {
      for (auto& p : periodic_) {
        const auto at = p->last + p->period;
        if (at <= now) {
          // Fell behind by a whole period: skip ahead rather than burst.
          p->last = at + p->period < now ? now : at;
          due = p->work;
          break;
        }
        if (!next || at < *next) {
          next = at;
        }
      }
    }
    if (due) {
      lock.unlock();
      due();
      lock.lock();
      continue;
    }
    if (next) {
      cv_.wait_until(lock, *next);
    } else {
      cv_.wait(lock);
    }
  }
}

struct Tool::Impl final : Logger {
  Environment env;
  ToolOptions options;
  ManifestInfo manifest;
  nt::NetworkTableInstance ntInstance;
  std::unique_ptr<Nt> nt;

  std::function<void(const json&, const json&)> configureHandler;
  std::function<void()> shutdownHandler;
  std::map<std::string, std::function<ActionResult(const json&)>> actions;
  std::shared_ptr<Worker> worker = std::make_shared<Worker>();
  std::vector<std::shared_ptr<Periodic::State>> periodic;

  std::unique_ptr<httplib::ws::WebSocketClient> ws;
  std::mutex sendMutex;
  bool registered = false;      // guarded by sendMutex
  std::vector<json> heldLogs;   // guarded by sendMutex
  bool channelClosing = false;  // guarded by sendMutex

  std::mutex healthMutex;
  Health health = Health::kOk;
  std::string healthReason;

  std::atomic<bool> stopRequested{false};
  std::atomic<int> exitCode{kExitOk};
  std::atomic<bool> ran{false};

  std::mutex beatMutex;
  std::condition_variable beatCv;
  bool beatStop = false;
  std::thread heartbeats;

  Impl(Environment e, ToolOptions o) : env(std::move(e)), options(std::move(o)) {
    manifest = ManifestInfo::load(options.manifest);
    if (manifest.id != env.toolId) {
      throw SdkError("the manifest's tool.id is '" + manifest.id + "' but the hub launched '" +
                     env.toolId + "'");
    }
    ntInstance = nt::NetworkTableInstance::Create();
    nt = std::make_unique<Nt>(ntInstance, env.toolId, manifest.publishes, manifest.subscribes);
  }

  ~Impl() override {
    worker->stop();
    stopHeartbeats();
    nt.reset();
    nt::NetworkTableInstance::Destroy(ntInstance);
  }

  Impl(const Impl&) = delete;
  Impl& operator=(const Impl&) = delete;

  // Logger
  void log(LogLevel level, std::string_view message, json fields) override {
    if (static_cast<int>(level) < static_cast<int>(env.logLevel)) {
      return;
    }
    json line = object();
    line["type"] = "log";
    line["level"] = toString(level);
    line["message"] = std::string(message);
    if (fields.is_object()) {
      line["fields"] = std::move(fields);
    }
    const std::lock_guard<std::mutex> lock(sendMutex);
    const bool open = ws != nullptr && ws->is_open();
    if (registered && open) {
      ws->send(line.to_string());
      // LCOV_EXCL_BR_LINE: a race with the channel opening and closing
    } else if (!ran || (open && !channelClosing)) {
      heldLogs.push_back(std::move(line));  // sent once registered
    } else {
      // No channel: stderr is still captured by the hub.
      std::fprintf(stderr, "[%s] %.*s\n", toString(level), static_cast<int>(message.size()),
                   message.data());
    }
  }

  bool send(const json& message) {
    const std::lock_guard<std::mutex> lock(sendMutex);
    // LCOV_EXCL_BR_LINE: a race with the channel closing
    return ws != nullptr && ws->send(message.to_string());
  }

  void fail(int code, const std::string& why) {
    std::fprintf(stderr, "gompeifield-sdk: %s\n", why.c_str());
    requestStop(code);
  }

  void requestStop(int code) {
    bool expected = false;
    if (stopRequested.compare_exchange_strong(expected, true)) {
      exitCode = code;
    }
  }

  void startHeartbeats(std::chrono::milliseconds interval) {
    heartbeats = std::thread([this, interval] {
      std::unique_lock<std::mutex> lock(beatMutex);
      while (!beatStop) {
        json beat = object();
        beat["type"] = "heartbeat";
        {
          const std::lock_guard<std::mutex> healthLock(healthMutex);
          beat["status"] = healthName(health);
          if (!healthReason.empty()) {
            beat["reason"] = healthReason;
          }
        }
        lock.unlock();
        send(beat);
        lock.lock();
        beatCv.wait_for(lock, interval, [this] { return beatStop; });
      }
    });
  }

  void stopHeartbeats() {
    {
      const std::lock_guard<std::mutex> lock(beatMutex);
      beatStop = true;
    }
    beatCv.notify_all();
    if (heartbeats.joinable()) {
      heartbeats.join();
    }
  }

  void onRegistered(const json& message) {
    const auto interval =
        std::chrono::milliseconds(message.get_value_or<long long>("heartbeat_interval_ms", 1000));
    {
      const std::lock_guard<std::mutex> lock(sendMutex);
      registered = true;
      for (const auto& line : heldLogs) {
        ws->send(line.to_string());
      }
      heldLogs.clear();
    }
    startHeartbeats(interval);
    ntInstance.SetServer(env.ntHost.c_str(), env.ntPort);
    ntInstance.StartClient4(env.toolId);
  }

  void onConfigure(const json& message) {
    json config = message.contains("config") && message["config"].contains("config")
                      ? message["config"]["config"]
                      : object();
    json field = message.contains("field") ? message["field"] : object();
    worker->post([this, config = std::move(config), field = std::move(field)] {
      try {
        if (configureHandler) {
          configureHandler(config, field);
        }
        worker->setPeriodicActive(true);
      } catch (const ConfigError& e) {
        log(LogLevel::kError, std::string("can't run with this config: ") + e.what(), json::null());
        requestStop(kExitConfigError);
      } catch (const std::exception& e) {
        log(LogLevel::kError, std::string("configure failed: ") + e.what(), json::null());
        requestStop(kExitFailure);
      }
    });
  }

  void onActionCall(const json& message) {
    const auto callId = message.get_value_or<std::string>("call_id", "");
    const auto action = message.get_value_or<std::string>("action", "");
    json params = message.contains("params") ? message["params"] : object();
    worker->post([this, callId, action, params = std::move(params)] {
      ActionResult result;
      const auto it = actions.find(action);
      if (it == actions.end()) {
        result = ActionResult::failure("this tool has no handler for '" + action + "'");
      } else {
        try {
          result = it->second(params);
        } catch (const std::exception& e) {
          result = ActionResult::failure(e.what());
        }
      }
      json outcome = object();
      outcome["ok"] = result.ok;
      if (!result.message.empty()) {
        outcome["message"] = result.message;
      }
      outcome["data"] = result.data.is_object() ? result.data : object();
      json reply = object();
      reply["type"] = "action.result";
      reply["call_id"] = callId;
      reply["result"] = std::move(outcome);
      send(reply);
    });
  }

  bool connect() {
    const auto url = env.webSocketUrl();
#ifndef CPPHTTPLIB_OPENSSL_SUPPORT
    if (url.rfind("wss://", 0) == 0) {
      fail(kExitFailure, "the hub is HTTPS but this SDK was built without TLS (GOMPEIFIELD_TLS)");
      return false;
    }
#endif
    auto client = std::make_unique<httplib::ws::WebSocketClient>(
        url, httplib::Headers{{"Authorization", "Bearer " + env.token}});
    client->set_read_timeout(0, 100'000);
#ifdef CPPHTTPLIB_OPENSSL_SUPPORT
    if (!env.hubCa.empty()) {
      client->set_ca_cert_path(env.hubCa.string());
    }
    client->enable_server_certificate_verification(true);
#endif
    if (!client->is_valid() || !client->connect()) {
      fail(kExitFailure, "can't connect to the hub at " + url);
      return false;
    }
    const std::lock_guard<std::mutex> lock(sendMutex);
    ws = std::move(client);
    return true;
  }

  int run() {
    if (ran.exchange(true)) {
      throw SdkError("Tool::run() can only be called once");
    }
    worker->start();
    if (!connect()) {
      worker->stop();
      return exitCode;
    }
    json reg = object();
    reg["type"] = "register";
    reg["tool_id"] = env.toolId;
    reg["manifest_sha256"] = manifest.sha256;
    reg["pid"] = currentPid();
    reg["sdk_version"] = kSdkVersion;
    reg["streams"] = json(jsoncons::json_array_arg);
    send(reg);

    const auto registerDeadline = Clock::now() + options.registerTimeout;
    bool isRegistered = false;
    std::string text;
    while (!stopRequested) {
      const auto result = ws->read(text);
      if (result == httplib::ws::ReadResult::Timeout) {
        if (!isRegistered && Clock::now() > registerDeadline) {
          fail(kExitFailure, "the hub didn't accept the registration in time");
        }
        continue;
      }
      if (result != httplib::ws::ReadResult::Text) {
        // LCOV_EXCL_BR_LINE: a race with requestStop()
        if (!stopRequested) {
          const auto reason = ws->close_reason();
          fail(kExitFailure, "the hub closed the control channel" +
                                 (reason.empty() ? std::string() : ": " + reason));
        }
        break;
      }
      json message;
      try {
        message = json::parse(text);
      } catch (const std::exception&) {
        continue;
      }
      const auto type = message.get_value_or<std::string>("type", "");
      if (type == "registered") {
        isRegistered = true;
        onRegistered(message);
      } else if (type == "configure") {
        onConfigure(message);
      } else if (type == "action.call") {
        onActionCall(message);
      } else if (type == "shutdown") {
        requestStop(kExitOk);
      }
      // "event" and anything newer: not for tools (yet).
    }

    // Shutdown: no more periodic work, then onShutdown after whatever is
    // queued, then flush NT and say goodbye.
    worker->setPeriodicActive(false);
    worker->post([this] {
      if (shutdownHandler) {
        try {
          shutdownHandler();
        } catch (const std::exception& e) {
          log(LogLevel::kError, std::string("shutdown handler failed: ") + e.what(), json::null());
        }
      }
    });
    worker->stop();
    stopHeartbeats();
    ntInstance.Flush();
    ntInstance.StopClient();
    {
      const std::lock_guard<std::mutex> lock(sendMutex);
      channelClosing = true;
      // Never registered: the hub would refuse these, so print them.
      for (const auto& line : heldLogs) {
        std::fprintf(stderr, "[%s] %s\n", line["level"].as<std::string>().c_str(),
                     line["message"].as<std::string>().c_str());
      }
      heldLogs.clear();
      if (ws->is_open()) {
        ws->close();
      }
    }
    return exitCode;
  }
};

Tool::Tool(Environment environment, ToolOptions options)
    : impl_(std::make_unique<Impl>(std::move(environment), std::move(options))) {}

Tool Tool::fromEnv(ToolOptions options) {
  return Tool(Environment::fromProcess(), std::move(options));
}

Tool::Tool(Tool&&) noexcept = default;
Tool& Tool::operator=(Tool&&) noexcept = default;
Tool::~Tool() = default;

const Environment& Tool::environment() const { return impl_->env; }
const std::filesystem::path& Tool::dataDir() const { return impl_->env.dataDir; }
Nt& Tool::nt() { return *impl_->nt; }
Logger& Tool::log() { return *impl_; }

void Tool::onConfigure(std::function<void(const json&, const json&)> handler) {
  impl_->configureHandler = std::move(handler);
}

void Tool::onShutdown(std::function<void()> handler) {
  impl_->shutdownHandler = std::move(handler);
}

void Tool::action(std::string id, std::function<ActionResult(const json&)> handler) {
  if (impl_->manifest.actions.count(id) == 0) {
    throw SdkError("action '" + id + "' isn't in the manifest's [[actions]]");
  }
  impl_->actions[std::move(id)] = std::move(handler);
}

Tool::Periodic Tool::every(std::chrono::nanoseconds period, std::function<void()> work) {
  if (period.count() <= 0) {
    throw SdkError("every() needs a positive period");
  }
  auto state = std::make_shared<Periodic::State>();
  state->worker = impl_->worker;
  state->period = period;
  Impl* impl = impl_.get();  // stable across moves of the Tool
  state->work = [impl, work = std::move(work)] {
    try {
      work();
    } catch (const std::exception& e) {
      impl->log(LogLevel::kError, std::string("periodic work failed: ") + e.what(), json::null());
      impl->requestStop(kExitFailure);
    }
  };
  impl_->worker->add(state);
  impl_->periodic.push_back(state);
  return Periodic(state);
}

void Tool::setHealth(Health health, std::string reason) {
  const std::lock_guard<std::mutex> lock(impl_->healthMutex);
  impl_->health = health;
  impl_->healthReason = health == Health::kOk ? std::string() : std::move(reason);
}

void Tool::requestStop(int exitCode) { impl_->requestStop(exitCode); }
bool Tool::stopping() const { return impl_->stopRequested; }

int Tool::run() { return impl_->run(); }

}  // namespace gompeifield::sdk
