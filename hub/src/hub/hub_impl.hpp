#pragma once

// Internals of gompeifield::hub::Hub, shared by hub.cpp (main loop, tool
// processes) and api.cpp (HTTP routes, WebSocket channel).
//
// Threads:
//  - the loop thread (Hub::run) owns every ToolSupervisor and child process.
//    Only it changes tool state. Other threads post Events to it.
//  - httplib's worker threads run HTTP handlers and one WebSocket handler per
//    connection. They read tool state under stateMutex and post Events.
//  - each child process has a waiter and two reader threads (platform layer).
//
// Lock order: stateMutex, then any store's own mutex. WebSocket sends never
// happen while stateMutex is held (the loop queues them in an outbox).

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <future>
#include <jsoncons/json.hpp>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "gompeifield/hub/auth.hpp"
#include "gompeifield/hub/bundle_store.hpp"
#include "gompeifield/hub/config_store.hpp"
#include "gompeifield/hub/hub.hpp"
#include "gompeifield/hub/log_store.hpp"
#include "gompeifield/hub/registry.hpp"
#include "gompeifield/manifest/manifest.hpp"
#include "gompeifield/platform/process.hpp"
#include "gompeifield/supervisor/tool_supervisor.hpp"
#include "nt_bridge.hpp"

namespace httplib {
class Server;
namespace ws {
class WebSocket;
}  // namespace ws
}  // namespace httplib

namespace gompeifield::hub {

// One WebSocket connection. The socket is only valid while its handler runs;
// detach() is called when it returns, after which send() does nothing.
class Connection {
 public:
  explicit Connection(httplib::ws::WebSocket& ws) : ws_(&ws) {}
  bool send(const jsoncons::json& message);
  void close(const std::string& reason);
  void detach();

 private:
  mutable std::mutex mutex_;
  httplib::ws::WebSocket* ws_;
};

enum class ToolSource { kFolder, kBundle };

struct ToolRuntime {
  ToolRuntime(InstalledTool installed, ToolSource from)
      : tool(std::make_shared<const InstalledTool>(std::move(installed))), source(from) {}

  // Both are replaced as a whole when the tool is upgraded or rolled back, so
  // other threads copy the pointers under stateMutex and use them after.
  std::shared_ptr<const InstalledTool> tool;
  std::shared_ptr<ToolConfigStore> config;
  ToolSource source;
  std::unique_ptr<supervisor::ToolSupervisor> supervisor;
  std::unique_ptr<platform::ChildProcess> process;
  std::uint64_t launch = 0;  // increases on every spawn; stale events are dropped
  long pid = 0;
  std::shared_ptr<Connection> connection;  // registered control channel
  std::vector<std::string> streams;
  bool pendingAutostart = false;

  // Last state published, so changes are announced once.
  std::string publishedState;
  std::string publishedReason;

  // A version waiting for the running one to stop (an upgrade, a rollback,
  // or the folder copy coming back when a bundle is removed).
  struct PendingSwap {
    InstalledTool tool;
    ToolSource source;
    bool start = false;          // start it once swapped (the old one was meant to run)
    bool probation = false;      // roll it back if it fails to come up
    std::string note;            // for the tool's log
    bool restoreConfig = false;  // a rollback: bring back a config the upgrade set aside
    bool removeBundle = false;   // the bundle is going away; delete its files once swapped
  };
  std::optional<PendingSwap> pending;
  bool removeWhenStopped = false;  // a removed bundle with no folder copy behind it

  // Set while an upgraded version is being watched. `until` is set once it
  // reaches running: it must stay up until then.
  bool onProbation = false;
  std::optional<std::chrono::steady_clock::time_point> probationUntil;
  std::string probationFrom;  // version it replaced
  jsoncons::json lastRollback = jsoncons::json::null();
};

// What a request handled on the loop thread sends back to its HTTP handler.
struct LoopReply {
  int status = 200;
  jsoncons::json body;  // ToolSummary, or null for 204
  std::string title;    // for a problem, when status >= 400
  std::string detail;
};

struct Event {
  enum class Kind {
    kLifecycle,     // action: start|stop|restart|enable|disable
    kExited,        // launch, code
    kRegister,      // connection, streams
    kHeartbeat,     // connection, status, reason
    kDisconnected,  // connection
    kConfigChanged,
    kFieldChanged,
    kInstall,   // staged, reply
    kRollback,  // reply
    kRemove,    // reply
  };
  Event(Kind k, std::string id) : kind(k), toolId(std::move(id)) {}

  Kind kind;
  std::string toolId;
  std::string action;
  std::uint64_t launch = 0;
  int code = 0;
  std::shared_ptr<Connection> connection;
  supervisor::HeartbeatStatus status = supervisor::HeartbeatStatus::kOk;
  std::string reason;
  std::vector<std::string> streams;
  std::shared_ptr<BundleStore::Staged> staged;
  std::shared_ptr<std::promise<LoopReply>> reply;
};

struct CallOutcome {
  bool delivered = false;  // false: the tool went away before answering
  jsoncons::json result;
};

struct PendingCall {
  std::string toolId;
  std::promise<CallOutcome> promise;
  bool done = false;
};

struct Hub::Impl {
  explicit Impl(HubOptions opts);
  ~Impl();

  // hub.cpp
  int run();
  void post(Event event);
  void log(LogLevel level, const std::string& message);
  void toolLog(const std::string& toolId, LogLevel level, LogSource source, std::string message,
               jsoncons::json fields = jsoncons::json::null());
  void broadcast(const std::string& event, const std::string& toolId, const jsoncons::json& data);
  [[nodiscard]] jsoncons::json configureMessage(const ToolRuntime& tool) const;
  void completeCalls(const std::string& toolId);

  // api.cpp
  void setUpRoutes();
  [[nodiscard]] jsoncons::json toolSummary(const ToolRuntime& tool) const;
  [[nodiscard]] jsoncons::json hubInfo() const;

  // Loop-thread helpers (hub.cpp). Called with stateMutex held.
  void handle(const Event& event);
  void execute(ToolRuntime& tool, const supervisor::Commands& commands);
  void spawn(ToolRuntime& tool);
  void runAutostart();
  void publishChanges();
  // Bundles (hub.cpp).
  [[nodiscard]] supervisor::Policy policyFor(const manifest::Manifest& manifest) const;
  void addTool(InstalledTool installed, ToolSource source, bool start);
  void install(const Event& event);
  void rollback(ToolRuntime& tool, const std::string& why, LoopReply* reply);
  void removeBundle(ToolRuntime& tool, LoopReply& reply);
  void beginSwap(ToolRuntime& tool, ToolRuntime::PendingSwap swap);
  void applySwap(ToolRuntime& tool);
  void finishSwaps();
  void watchProbation();
  void recomputeStartOrder();
  [[nodiscard]] std::optional<InstalledTool> folderCopy(const std::string& id);
  void stopAllInOrder();

  HubOptions options;
  manifest::ManifestLoader loader;
  supervisor::SteadyTimeSource time;
  std::atomic<bool> stopRequested{false};
  std::atomic<bool> stopping{false};      // tools are being stopped: no new work
  std::atomic<bool> toolsStopped{false};  // until then, tools keep their channels

  int httpPort = 0;
  bool tlsEnabled = false;
  std::string tlsFingerprint;
  std::filesystem::path tlsCertificate;
  std::string hubUrl;
  std::string ntServer;

  mutable std::mutex stateMutex;
  std::map<std::string, std::shared_ptr<ToolRuntime>> tools;
  std::vector<std::filesystem::path> folderDirs;  // toolsDirs that exist
  std::unique_ptr<BundleStore> bundles;
  std::vector<std::string> startOrder;  // dependency order (empty if it couldn't be computed)

  std::mutex queueMutex;
  std::condition_variable queueCv;
  std::deque<Event> queue;

  // Sends the loop decided on while holding stateMutex; flushed after.
  std::vector<std::pair<std::shared_ptr<Connection>, jsoncons::json>> outbox;
  std::vector<std::pair<std::shared_ptr<Connection>, std::string>> closeBox;

  std::mutex subscribersMutex;
  std::set<std::shared_ptr<Connection>> subscribers;

  // Events for subscribers go through one sender thread, so no caller ever
  // blocks on a slow dashboard connection.
  void startEventSender();
  void stopEventSender();
  std::mutex eventMutex;
  std::condition_variable eventCv;
  std::deque<jsoncons::json> eventQueue;
  bool eventStop = false;
  std::thread eventThread;

  std::mutex callsMutex;
  std::map<std::string, std::shared_ptr<PendingCall>> calls;
  std::atomic<std::uint64_t> nextCallId{1};

  std::unique_ptr<FieldConfigStore> field;
  std::unique_ptr<LogStore> logs;
  SessionStore sessions;
  ToolTokens tokens;
  NtBridge nt;
  std::unique_ptr<httplib::Server> server;
  std::thread serverThread;
  std::mutex hubLogMutex;
};

}  // namespace gompeifield::hub
