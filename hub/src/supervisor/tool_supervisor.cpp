#include "gompeifield/supervisor/tool_supervisor.hpp"

#include <algorithm>
#include <utility>

namespace gompeifield::supervisor {

std::string_view toString(ToolState state) {
  switch (state) {
    case ToolState::kStopped:
      return "stopped";
    case ToolState::kStarting:
      return "starting";
    case ToolState::kRegistering:
      return "registering";
    case ToolState::kRunning:
      return "running";
    case ToolState::kDegraded:
      return "degraded";
    case ToolState::kStopping:
      return "stopping";
    case ToolState::kCrashed:
      return "crashed";
    case ToolState::kConfigError:
      return "config-error";
    case ToolState::kDisabled:
      return "disabled";
  }
  return "stopped";  // LCOV_EXCL_LINE: every state is handled above
}

Policy Policy::fromManifest(const manifest::Manifest& manifest) {
  Policy policy;
  policy.startupTimeout = manifest.startupTimeout;
  policy.shutdownTimeout = manifest.shutdownTimeout;
  policy.restart = manifest.restart;
  return policy;
}

ToolSupervisor::ToolSupervisor(std::string toolId, Policy policy, const TimeSource& time)
    : toolId_(std::move(toolId)), policy_(policy), time_(time) {}

bool ToolSupervisor::processAlive() const {
  switch (state_) {
    case ToolState::kStarting:
    case ToolState::kRegistering:
    case ToolState::kRunning:
    case ToolState::kDegraded:
    case ToolState::kStopping:
      return true;
    default:
      return false;
  }
}

Duration ToolSupervisor::backoffFor(int crashCount) const {
  Duration delay = policy_.backoffInitial;
  for (int i = 1; i < crashCount && delay < policy_.backoffMax; ++i) {
    delay *= 2;
  }
  return std::min(delay, policy_.backoffMax);
}

void ToolSupervisor::enter(ToolState state, std::string why) {
  state_ = state;
  reason_ = std::move(why);
}

Commands ToolSupervisor::beginSpawn() {
  enter(ToolState::kStarting, {});
  spawnedAt_ = time_.now();
  killSent_ = false;
  killCause_ = KillCause::kNone;
  afterStop_ = AfterStop::kNothing;
  nextRestartAt_.reset();
  return {{CommandKind::kSpawn}};
}

Commands ToolSupervisor::beginStop() {
  const bool registered = state_ == ToolState::kRunning || state_ == ToolState::kDegraded;
  enter(ToolState::kStopping, "stop requested");
  stopRequestedAt_ = time_.now();
  killCause_ = KillCause::kStop;
  if (killSent_) {
    return {};  // a kill is already on its way
  }
  if (!registered) {
    // No control channel yet, so there's nobody to send `shutdown` to.
    killSent_ = true;
    return {{CommandKind::kKill}};
  }
  return {{CommandKind::kSendShutdown, policy_.shutdownTimeout}};
}

void ToolSupervisor::pruneCrashes(TimePoint now) {
  while (!crashTimes_.empty() && now - crashTimes_.front() >= policy_.crashLoopWindow) {
    crashTimes_.pop_front();
  }
}

void ToolSupervisor::handleCrash(const std::string& why) {
  killSent_ = false;
  killCause_ = KillCause::kNone;
  nextRestartAt_.reset();

  if (policy_.restart == manifest::RestartPolicy::kNever) {
    enter(ToolState::kCrashed, why + "; not restarting (restart policy: never)");
    return;
  }

  const TimePoint now = time_.now();
  crashTimes_.push_back(now);
  pruneCrashes(now);
  const int crashes = crashesInWindow();

  if (crashes >= policy_.crashLoopLimit) {
    nextRestartAt_.reset();
    enter(ToolState::kDisabled,
          "crash loop: " + std::to_string(crashes) + " crashes within the window; last: " + why);
    return;
  }

  const Duration delay = backoffFor(crashes);
  nextRestartAt_ = now + delay;
  enter(ToolState::kCrashed, why + "; restarting in " + std::to_string(delay.count()) + " ms");
}

Commands ToolSupervisor::start() {
  switch (state_) {
    case ToolState::kStopped:
    case ToolState::kCrashed:
    case ToolState::kConfigError:
      return beginSpawn();
    case ToolState::kStopping:
      afterStop_ = AfterStop::kRestart;
      return {};
    default:
      return {};  // already running or starting, or disabled
  }
}

Commands ToolSupervisor::stop() {
  switch (state_) {
    case ToolState::kStarting:
    case ToolState::kRegistering:
    case ToolState::kRunning:
    case ToolState::kDegraded:
      afterStop_ = AfterStop::kNothing;
      return beginStop();
    case ToolState::kStopping:
      afterStop_ = AfterStop::kNothing;
      return {};
    case ToolState::kCrashed:
    case ToolState::kConfigError:
      nextRestartAt_.reset();
      enter(ToolState::kStopped, "stopped");
      return {};
    default:
      return {};
  }
}

Commands ToolSupervisor::restart() {
  if (processAlive()) {
    Commands commands = state_ == ToolState::kStopping ? Commands{} : beginStop();
    afterStop_ = AfterStop::kRestart;
    return commands;
  }
  return start();
}

Commands ToolSupervisor::enable() {
  // LCOV_EXCL_BR_LINE: a disabled tool has no process
  if (state_ != ToolState::kDisabled || processAlive()) {
    return {};
  }
  crashTimes_.clear();
  nextRestartAt_.reset();
  enter(ToolState::kStopped, {});
  return {};
}

Commands ToolSupervisor::disable() {
  if (state_ == ToolState::kDisabled) {
    return {};
  }
  if (processAlive()) {
    Commands commands = state_ == ToolState::kStopping ? Commands{} : beginStop();
    afterStop_ = AfterStop::kDisable;
    return commands;
  }
  nextRestartAt_.reset();
  enter(ToolState::kDisabled, "disabled");
  return {};
}

Commands ToolSupervisor::configChanged() {
  if (state_ != ToolState::kConfigError) {
    return {};
  }
  crashTimes_.clear();
  return beginSpawn();
}

Commands ToolSupervisor::onSpawned() {
  if (state_ == ToolState::kStarting) {
    enter(ToolState::kRegistering, {});
  }
  return {};
}

Commands ToolSupervisor::onSpawnFailed(std::string_view why) {
  if (state_ == ToolState::kStarting) {
    handleCrash("spawn failed: " + std::string(why));
  } else if (state_ == ToolState::kStopping) {
    enter(ToolState::kStopped, "stopped");
  }
  return {};
}

Commands ToolSupervisor::onRegistered() {
  if (state_ == ToolState::kStarting || state_ == ToolState::kRegistering) {
    enter(ToolState::kRunning, {});
    lastHeartbeat_ = time_.now();
  }
  return {};
}

Commands ToolSupervisor::onHeartbeat(HeartbeatStatus status, std::string_view why) {
  if (state_ != ToolState::kRunning && state_ != ToolState::kDegraded) {
    return {};
  }
  lastHeartbeat_ = time_.now();
  switch (status) {
    case HeartbeatStatus::kOk:
      enter(ToolState::kRunning, {});
      break;
    case HeartbeatStatus::kDegraded:
      enter(ToolState::kDegraded, std::string(why));
      break;
    case HeartbeatStatus::kError:
      enter(ToolState::kDegraded, "error: " + std::string(why));
      break;
  }
  return {};
}

Commands ToolSupervisor::onExited(int exitCode) {
  if (!processAlive()) {
    return {};
  }

  if (state_ == ToolState::kStopping) {
    killSent_ = false;
    killCause_ = KillCause::kNone;
    const AfterStop next = std::exchange(afterStop_, AfterStop::kNothing);
    switch (next) {
      case AfterStop::kRestart:
        return beginSpawn();
      case AfterStop::kDisable:
        enter(ToolState::kDisabled, "disabled");
        return {};
      case AfterStop::kNothing:
        enter(ToolState::kStopped, "stopped");
        return {};
    }
  }

  if (killCause_ == KillCause::kStartupTimeout) {
    handleCrash("didn't register within " + std::to_string(policy_.startupTimeout.count()) + " ms");
    return {};
  }
  if (killCause_ == KillCause::kUnresponsive) {
    handleCrash("unresponsive: missed " + std::to_string(policy_.restartAfterMissed) +
                " heartbeats");
    return {};
  }

  if (exitCode == kExitConfigError) {
    killSent_ = false;
    nextRestartAt_.reset();
    enter(ToolState::kConfigError,
          "exited with code 78: can't run with this config; fix the config to retry");
    return {};
  }

  if (exitCode == 0) {
    killSent_ = false;
    if (policy_.restart == manifest::RestartPolicy::kAlways) {
      // A clean exit isn't a crash, so it doesn't count toward the crash loop.
      nextRestartAt_ = time_.now() + policy_.backoffInitial;
      enter(ToolState::kCrashed, "exited with code 0; restarting (restart policy: always)");
    } else {
      enter(ToolState::kStopped, "exited with code 0");
    }
    return {};
  }

  handleCrash("exited with code " + std::to_string(exitCode));
  return {};
}

Commands ToolSupervisor::tick() {
  const TimePoint now = time_.now();
  pruneCrashes(now);

  switch (state_) {
    case ToolState::kStarting:
    case ToolState::kRegistering:
      if (!killSent_ && now - spawnedAt_ >= policy_.startupTimeout) {
        killSent_ = true;
        killCause_ = KillCause::kStartupTimeout;
        return {{CommandKind::kKill}};
      }
      return {};

    case ToolState::kRunning:
    case ToolState::kDegraded: {
      if (killSent_) {
        return {};
      }
      const auto missed = (now - lastHeartbeat_) / policy_.heartbeatInterval;
      if (missed >= policy_.restartAfterMissed) {
        killSent_ = true;
        killCause_ = KillCause::kUnresponsive;
        return {{CommandKind::kKill}};
      }
      if (missed >= policy_.degradedAfterMissed && state_ == ToolState::kRunning) {
        enter(ToolState::kDegraded, "missed " + std::to_string(missed) + " heartbeats");
      }
      return {};
    }

    case ToolState::kStopping:
      if (!killSent_ && now - stopRequestedAt_ >= policy_.shutdownTimeout) {
        killSent_ = true;
        return {{CommandKind::kKill}};
      }
      return {};

    case ToolState::kCrashed:
      if (nextRestartAt_ && now >= *nextRestartAt_) {
        return beginSpawn();
      }
      return {};

    default:
      return {};
  }
}

}  // namespace gompeifield::supervisor
