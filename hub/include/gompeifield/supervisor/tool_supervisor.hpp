#pragma once

// The per-tool supervisor state machine (docs/ARCHITECTURE.md, Supervisor).
//
// Pure logic: it never touches processes or sockets. Callers feed it events
// (operator requests, process events, ticks) and carry out the Commands it
// returns. Time comes from a TimeSource, so tests drive it with a fake clock.

#include <chrono>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "gompeifield/manifest/manifest.hpp"

namespace gompeifield::supervisor {

using Clock = std::chrono::steady_clock;
using TimePoint = Clock::time_point;
using Duration = std::chrono::milliseconds;

class TimeSource {
 public:
  virtual ~TimeSource() = default;
  [[nodiscard]] virtual TimePoint now() const = 0;
};

class SteadyTimeSource final : public TimeSource {
 public:
  [[nodiscard]] TimePoint now() const override { return Clock::now(); }
};

// Matches the ToolState enum in api/openapi.yaml.
enum class ToolState {
  kStopped,      // installed, not running
  kStarting,     // spawn requested
  kRegistering,  // process up, waiting for `register`
  kRunning,
  kDegraded,     // running, but heartbeats are late or the tool reports a problem
  kStopping,     // shutdown requested, waiting for exit
  kCrashed,      // exited unexpectedly; may have a restart scheduled
  kConfigError,  // exited with code 78; waits for a config change
  kDisabled,     // crash loop or disabled by a person; needs enable()
};

std::string_view toString(ToolState state);

enum class HeartbeatStatus { kOk, kDegraded, kError };

// Exit code meaning "can't run with this config" (sysexits EX_CONFIG).
inline constexpr int kExitConfigError = 78;

struct Policy {
  Duration startupTimeout{std::chrono::seconds{15}};
  Duration shutdownTimeout{std::chrono::seconds{5}};
  Duration heartbeatInterval{std::chrono::seconds{1}};
  int degradedAfterMissed = 3;
  int restartAfterMissed = 10;
  Duration backoffInitial{std::chrono::seconds{1}};
  Duration backoffMax{std::chrono::seconds{60}};
  int crashLoopLimit = 5;
  Duration crashLoopWindow{std::chrono::minutes{5}};
  manifest::RestartPolicy restart = manifest::RestartPolicy::kOnFailure;

  // Defaults above, with the manifest's timeouts and restart policy.
  static Policy fromManifest(const manifest::Manifest& manifest);
};

enum class CommandKind {
  kSpawn,         // start the tool process
  kSendShutdown,  // send `shutdown` over the control channel
  kKill,          // end the process group / job now
};

struct Command {
  CommandKind kind;
  Duration shutdownDeadline{0};  // for kSendShutdown: time before the hub kills it

  bool operator==(const Command&) const = default;
};

using Commands = std::vector<Command>;

class ToolSupervisor {
 public:
  ToolSupervisor(std::string toolId, Policy policy, const TimeSource& time);

  // Operator requests (dashboard, API, hub startup).
  Commands start();
  Commands stop();
  Commands restart();
  Commands enable();
  Commands disable();
  Commands configChanged();

  // Process and control-channel events.
  Commands onSpawned();
  Commands onSpawnFailed(std::string_view why);
  Commands onRegistered();
  Commands onHeartbeat(HeartbeatStatus status, std::string_view why = {});
  Commands onExited(int exitCode);

  // Call regularly (e.g. every 100 ms) to run timeouts and scheduled restarts.
  Commands tick();

  [[nodiscard]] const std::string& toolId() const { return toolId_; }
  [[nodiscard]] ToolState state() const { return state_; }
  [[nodiscard]] const std::string& reason() const { return reason_; }
  [[nodiscard]] int crashesInWindow() const { return static_cast<int>(crashTimes_.size()); }
  [[nodiscard]] std::optional<TimePoint> nextRestartAt() const { return nextRestartAt_; }
  [[nodiscard]] bool processAlive() const;
  [[nodiscard]] const Policy& policy() const { return policy_; }

  // Delay before restart number `crashCount` (1-based): initial * 2^(n-1), capped.
  [[nodiscard]] Duration backoffFor(int crashCount) const;

 private:
  enum class KillCause { kNone, kStop, kStartupTimeout, kUnresponsive };
  enum class AfterStop { kNothing, kRestart, kDisable };

  Commands beginSpawn();
  Commands beginStop();
  void handleCrash(const std::string& why);
  void pruneCrashes(TimePoint now);
  void enter(ToolState state, std::string why);

  std::string toolId_;
  Policy policy_;
  const TimeSource& time_;

  ToolState state_ = ToolState::kStopped;
  std::string reason_;

  TimePoint spawnedAt_{};
  TimePoint lastHeartbeat_{};
  TimePoint stopRequestedAt_{};
  bool killSent_ = false;
  KillCause killCause_ = KillCause::kNone;
  AfterStop afterStop_ = AfterStop::kNothing;
  std::optional<TimePoint> nextRestartAt_;
  std::deque<TimePoint> crashTimes_;
};

}  // namespace gompeifield::supervisor
