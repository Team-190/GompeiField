#include "gompeifield/supervisor/tool_supervisor.hpp"

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;
using gompeifield::manifest::RestartPolicy;
using gompeifield::supervisor::Command;
using gompeifield::supervisor::CommandKind;
using gompeifield::supervisor::Commands;
using gompeifield::supervisor::HeartbeatStatus;
using gompeifield::supervisor::kExitConfigError;
using gompeifield::supervisor::Policy;
using gompeifield::supervisor::TimePoint;
using gompeifield::supervisor::TimeSource;
using gompeifield::supervisor::ToolState;
using gompeifield::supervisor::ToolSupervisor;

class FakeTime final : public TimeSource {
 public:
  [[nodiscard]] TimePoint now() const override { return now_; }
  void advance(std::chrono::milliseconds by) { now_ += by; }

 private:
  TimePoint now_{std::chrono::hours{1}};
};

const Commands kNone{};
const Commands kSpawn{{CommandKind::kSpawn}};
const Commands kKill{{CommandKind::kKill}};

Commands shutdownWith(std::chrono::milliseconds deadline) {
  return {{CommandKind::kSendShutdown, deadline}};
}

class SupervisorTest : public ::testing::Test {
 protected:
  explicit SupervisorTest(Policy policy = {}) : sup(std::string("hellofield"), policy, time) {}

  // Takes the tool from stopped to running.
  void bringUp() {
    ASSERT_EQ(sup.start(), kSpawn);
    sup.onSpawned();
    sup.onRegistered();
    ASSERT_EQ(sup.state(), ToolState::kRunning);
  }

  // Runs ticks every 100 ms for `span`, collecting the commands.
  Commands tickFor(std::chrono::milliseconds span) {
    Commands all;
    for (auto t = 0ms; t < span; t += 100ms) {
      time.advance(100ms);
      for (const auto& c : sup.tick()) {
        all.push_back(c);
      }
    }
    return all;
  }

  // Keeps the tool's heartbeats on time for `span`.
  void heartbeatFor(std::chrono::milliseconds span) {
    for (auto t = 0ms; t < span; t += 1000ms) {
      time.advance(1000ms);
      sup.onHeartbeat(HeartbeatStatus::kOk);
      EXPECT_EQ(sup.tick(), kNone);
    }
  }

  FakeTime time;
  ToolSupervisor sup;
};

// ---- Normal lifecycle -------------------------------------------------------

TEST_F(SupervisorTest, StartsStopped) {
  EXPECT_EQ(sup.state(), ToolState::kStopped);
  EXPECT_FALSE(sup.processAlive());
  EXPECT_EQ(sup.tick(), kNone);
}

TEST_F(SupervisorTest, StartRegisterRun) {
  EXPECT_EQ(sup.start(), kSpawn);
  EXPECT_EQ(sup.state(), ToolState::kStarting);
  EXPECT_TRUE(sup.processAlive());
  sup.onSpawned();
  EXPECT_EQ(sup.state(), ToolState::kRegistering);
  sup.onRegistered();
  EXPECT_EQ(sup.state(), ToolState::kRunning);
}

TEST_F(SupervisorTest, StartIsIdempotent) {
  bringUp();
  EXPECT_EQ(sup.start(), kNone);
  EXPECT_EQ(sup.state(), ToolState::kRunning);
}

TEST_F(SupervisorTest, GracefulStop) {
  bringUp();
  EXPECT_EQ(sup.stop(), shutdownWith(5s));
  EXPECT_EQ(sup.state(), ToolState::kStopping);
  EXPECT_EQ(sup.stop(), kNone);  // already stopping
  time.advance(1s);
  EXPECT_EQ(sup.tick(), kNone);
  sup.onExited(0);
  EXPECT_EQ(sup.state(), ToolState::kStopped);
  EXPECT_EQ(sup.crashesInWindow(), 0);
}

TEST_F(SupervisorTest, StopKillsAfterShutdownTimeout) {
  bringUp();
  sup.stop();
  EXPECT_EQ(tickFor(4900ms), kNone);
  EXPECT_EQ(tickFor(100ms), kKill);
  EXPECT_EQ(tickFor(2s), kNone);  // only one kill
  sup.onExited(-9);
  EXPECT_EQ(sup.state(), ToolState::kStopped);  // a forced stop isn't a crash
  EXPECT_EQ(sup.crashesInWindow(), 0);
}

TEST_F(SupervisorTest, StopBeforeRegistrationKillsAtOnce) {
  sup.start();
  sup.onSpawned();
  EXPECT_EQ(sup.stop(), kKill);  // no control channel to send shutdown on
  sup.onExited(-9);
  EXPECT_EQ(sup.state(), ToolState::kStopped);
}

TEST_F(SupervisorTest, StartWhileStoppingRestartsAfterExit) {
  bringUp();
  sup.stop();
  EXPECT_EQ(sup.start(), kNone);
  EXPECT_EQ(sup.onExited(0), kSpawn);
  EXPECT_EQ(sup.state(), ToolState::kStarting);
}

TEST_F(SupervisorTest, RestartWhileRunning) {
  bringUp();
  EXPECT_EQ(sup.restart(), shutdownWith(5s));
  EXPECT_EQ(sup.onExited(0), kSpawn);
  EXPECT_EQ(sup.state(), ToolState::kStarting);
}

TEST_F(SupervisorTest, RestartWhileStoppedJustStarts) { EXPECT_EQ(sup.restart(), kSpawn); }

TEST_F(SupervisorTest, ExitZeroIsANormalStop) {
  bringUp();
  sup.onExited(0);
  EXPECT_EQ(sup.state(), ToolState::kStopped);
  EXPECT_EQ(tickFor(10s), kNone);  // on-failure: no restart
}

TEST_F(SupervisorTest, LateEventsAreIgnored) {
  EXPECT_EQ(sup.onRegistered(), kNone);
  EXPECT_EQ(sup.onHeartbeat(HeartbeatStatus::kOk), kNone);
  EXPECT_EQ(sup.onExited(1), kNone);
  EXPECT_EQ(sup.state(), ToolState::kStopped);
}

// ---- Startup timeout --------------------------------------------------------

TEST_F(SupervisorTest, KillsToolThatNeverRegisters) {
  sup.start();
  sup.onSpawned();
  EXPECT_EQ(tickFor(14900ms), kNone);
  EXPECT_EQ(tickFor(100ms), kKill);
  sup.onExited(-9);
  EXPECT_EQ(sup.state(), ToolState::kCrashed);
  EXPECT_NE(sup.reason().find("didn't register"), std::string::npos) << sup.reason();
  EXPECT_EQ(sup.crashesInWindow(), 1);
}

TEST_F(SupervisorTest, SpawnFailureIsACrash) {
  sup.start();
  sup.onSpawnFailed("no such file");
  EXPECT_EQ(sup.state(), ToolState::kCrashed);
  EXPECT_NE(sup.reason().find("no such file"), std::string::npos);
}

// ---- Heartbeats -------------------------------------------------------------

TEST_F(SupervisorTest, SpawnFailureAfterStopIsJustStopped) {
  ASSERT_EQ(sup.start(), kSpawn);
  sup.stop();
  ASSERT_EQ(sup.state(), ToolState::kStopping);
  EXPECT_EQ(sup.onSpawnFailed("no such file"), kNone);
  EXPECT_EQ(sup.state(), ToolState::kStopped);
  EXPECT_EQ(sup.crashesInWindow(), 0);
}

TEST_F(SupervisorTest, EnableAndDisableTwiceChangeNothing) {
  EXPECT_EQ(sup.enable(), kNone);
  EXPECT_EQ(sup.state(), ToolState::kStopped);
  sup.disable();
  EXPECT_EQ(sup.disable(), kNone);
  EXPECT_EQ(sup.state(), ToolState::kDisabled);
}

TEST_F(SupervisorTest, OnTimeHeartbeatsStayRunning) {
  bringUp();
  heartbeatFor(30s);
  EXPECT_EQ(sup.state(), ToolState::kRunning);
}

TEST_F(SupervisorTest, MissedHeartbeatsDegradeThenRestart) {
  bringUp();
  EXPECT_EQ(tickFor(2900ms), kNone);
  EXPECT_EQ(sup.state(), ToolState::kRunning);
  EXPECT_EQ(tickFor(100ms), kNone);  // 3 missed
  EXPECT_EQ(sup.state(), ToolState::kDegraded);
  EXPECT_NE(sup.reason().find("missed 3 heartbeats"), std::string::npos) << sup.reason();

  EXPECT_EQ(tickFor(6900ms), kNone);
  EXPECT_EQ(tickFor(100ms), kKill);  // 10 missed
  EXPECT_EQ(tickFor(100ms), kNone);  // killed once
  sup.onExited(-9);
  EXPECT_EQ(sup.state(), ToolState::kCrashed);
  EXPECT_NE(sup.reason().find("unresponsive"), std::string::npos) << sup.reason();
}

TEST_F(SupervisorTest, HeartbeatRecoversFromDegraded) {
  bringUp();
  tickFor(3s);
  ASSERT_EQ(sup.state(), ToolState::kDegraded);
  sup.onHeartbeat(HeartbeatStatus::kOk);
  EXPECT_EQ(sup.state(), ToolState::kRunning);
  EXPECT_TRUE(sup.reason().empty());
}

TEST_F(SupervisorTest, ToolReportedStatus) {
  bringUp();
  sup.onHeartbeat(HeartbeatStatus::kDegraded, "camera 3 offline");
  EXPECT_EQ(sup.state(), ToolState::kDegraded);
  EXPECT_EQ(sup.reason(), "camera 3 offline");
  sup.onHeartbeat(HeartbeatStatus::kError, "router unreachable");
  EXPECT_EQ(sup.state(), ToolState::kDegraded);
  EXPECT_EQ(sup.reason(), "error: router unreachable");
  sup.onHeartbeat(HeartbeatStatus::kOk);
  EXPECT_EQ(sup.state(), ToolState::kRunning);
}

TEST_F(SupervisorTest, StopDuringUnresponsiveKillEndsStopped) {
  bringUp();
  ASSERT_EQ(tickFor(10s), kKill);
  EXPECT_EQ(sup.stop(), kNone);  // kill already sent
  sup.onExited(-9);
  EXPECT_EQ(sup.state(), ToolState::kStopped);
}

// ---- Crashes, backoff, crash loop ------------------------------------------

TEST_F(SupervisorTest, BackoffDoublesAndCaps) {
  EXPECT_EQ(sup.backoffFor(1), 1s);
  EXPECT_EQ(sup.backoffFor(2), 2s);
  EXPECT_EQ(sup.backoffFor(3), 4s);
  EXPECT_EQ(sup.backoffFor(6), 32s);
  EXPECT_EQ(sup.backoffFor(7), 60s);
  EXPECT_EQ(sup.backoffFor(100), 60s);
}

TEST_F(SupervisorTest, CrashRestartsAfterBackoff) {
  bringUp();
  sup.onExited(1);
  EXPECT_EQ(sup.state(), ToolState::kCrashed);
  EXPECT_NE(sup.reason().find("exited with code 1"), std::string::npos);
  ASSERT_TRUE(sup.nextRestartAt().has_value());
  EXPECT_EQ(tickFor(900ms), kNone);
  EXPECT_EQ(tickFor(100ms), kSpawn);
  EXPECT_EQ(sup.state(), ToolState::kStarting);
}

TEST_F(SupervisorTest, RepeatedCrashesBackOffLonger) {
  const std::chrono::milliseconds expected[] = {1s, 2s, 4s, 8s};
  for (const auto delay : expected) {
    bringUp();
    sup.onExited(1);
    EXPECT_EQ(tickFor(delay - 100ms), kNone) << delay.count();
    EXPECT_EQ(tickFor(100ms), kSpawn) << delay.count();
    sup.stop();
    sup.onExited(0);
  }
}

TEST_F(SupervisorTest, CrashLoopDisables) {
  for (int i = 0; i < 4; ++i) {
    bringUp();
    sup.onExited(1);
    ASSERT_EQ(sup.state(), ToolState::kCrashed);
    tickFor(sup.backoffFor(i + 1));
    sup.stop();
    sup.onExited(0);
  }
  bringUp();
  sup.onExited(1);  // 5th crash inside 5 minutes
  EXPECT_EQ(sup.state(), ToolState::kDisabled);
  EXPECT_NE(sup.reason().find("crash loop"), std::string::npos) << sup.reason();
  EXPECT_EQ(tickFor(2min), kNone);
  EXPECT_EQ(sup.start(), kNone);  // stays disabled until enabled
}

TEST_F(SupervisorTest, CrashesOutsideWindowDontCount) {
  for (int i = 0; i < 4; ++i) {
    bringUp();
    sup.onExited(1);
    sup.stop();
    time.advance(2min);  // spread out: at most 3 inside any 5-minute window
  }
  EXPECT_LE(sup.crashesInWindow(), 3);
  bringUp();
  sup.onExited(1);
  EXPECT_EQ(sup.state(), ToolState::kCrashed);
}

TEST_F(SupervisorTest, EnableClearsCrashHistory) {
  bringUp();
  sup.disable();
  sup.onExited(0);
  ASSERT_EQ(sup.state(), ToolState::kDisabled);
  sup.enable();
  EXPECT_EQ(sup.state(), ToolState::kStopped);
  EXPECT_EQ(sup.crashesInWindow(), 0);
  EXPECT_EQ(sup.start(), kSpawn);
}

TEST_F(SupervisorTest, AConfigErrorCanBeStoppedOrStartedByHand) {
  bringUp();
  sup.onExited(kExitConfigError);
  ASSERT_EQ(sup.state(), ToolState::kConfigError);
  EXPECT_EQ(sup.stop(), kNone);
  EXPECT_EQ(sup.state(), ToolState::kStopped);
  bringUp();
  sup.onExited(kExitConfigError);
  EXPECT_EQ(sup.start(), kSpawn);
}

TEST_F(SupervisorTest, RestartOrDisableWhileStopping) {
  bringUp();
  sup.stop();
  EXPECT_EQ(sup.restart(), kNone);  // it's already on its way down
  EXPECT_EQ(sup.onExited(0), kSpawn);
  sup.onSpawned();
  sup.onRegistered();
  sup.stop();
  EXPECT_EQ(sup.disable(), kNone);
  EXPECT_EQ(sup.onExited(0), kNone);
  EXPECT_EQ(sup.state(), ToolState::kDisabled);
}

TEST_F(SupervisorTest, SpawnEventsOutOfOrder) {
  sup.onSpawned();
  EXPECT_EQ(sup.state(), ToolState::kStopped);
  sup.start();
  sup.onRegistered();  // before the hub heard that it started
  EXPECT_EQ(sup.state(), ToolState::kRunning);
  sup.onSpawned();
  sup.onSpawnFailed("too late");
  EXPECT_EQ(sup.state(), ToolState::kRunning);
}

TEST_F(SupervisorTest, KillsAToolThatNeverFinishesStarting) {
  sup.start();
  EXPECT_EQ(sup.tick(), kNone);
  time.advance(sup.policy().startupTimeout);
  EXPECT_EQ(sup.tick(), kKill);
}

TEST_F(SupervisorTest, StopCancelsScheduledRestart) {
  bringUp();
  sup.onExited(1);
  EXPECT_EQ(sup.stop(), kNone);
  EXPECT_EQ(sup.state(), ToolState::kStopped);
  EXPECT_EQ(tickFor(5s), kNone);
}

TEST_F(SupervisorTest, StartDuringBackoffStartsNow) {
  bringUp();
  sup.onExited(1);
  EXPECT_EQ(sup.start(), kSpawn);
}

// ---- Exit code 78 -----------------------------------------------------------

TEST_F(SupervisorTest, ConfigErrorWaitsForConfigChange) {
  bringUp();
  sup.onExited(kExitConfigError);
  EXPECT_EQ(sup.state(), ToolState::kConfigError);
  EXPECT_EQ(sup.crashesInWindow(), 0);
  EXPECT_EQ(tickFor(5min), kNone);  // never retries on its own
  EXPECT_EQ(sup.configChanged(), kSpawn);
  EXPECT_EQ(sup.state(), ToolState::kStarting);
}

TEST_F(SupervisorTest, ConfigChangedOnlyMattersInConfigError) {
  bringUp();
  EXPECT_EQ(sup.configChanged(), kNone);
  EXPECT_EQ(sup.state(), ToolState::kRunning);
}

// ---- Disable ----------------------------------------------------------------

TEST_F(SupervisorTest, DisableRunningToolStopsItFirst) {
  bringUp();
  EXPECT_EQ(sup.disable(), shutdownWith(5s));
  EXPECT_EQ(sup.state(), ToolState::kStopping);
  sup.onExited(0);
  EXPECT_EQ(sup.state(), ToolState::kDisabled);
}

TEST_F(SupervisorTest, DisableStoppedTool) {
  EXPECT_EQ(sup.disable(), kNone);
  EXPECT_EQ(sup.state(), ToolState::kDisabled);
  EXPECT_EQ(sup.start(), kNone);
}

// ---- Restart policies -------------------------------------------------------

class NeverRestartTest : public SupervisorTest {
 protected:
  NeverRestartTest() : SupervisorTest(neverPolicy()) {}
  static Policy neverPolicy() {
    Policy p;
    p.restart = RestartPolicy::kNever;
    return p;
  }
};

TEST_F(NeverRestartTest, CrashStaysDown) {
  bringUp();
  sup.onExited(1);
  EXPECT_EQ(sup.state(), ToolState::kCrashed);
  EXPECT_FALSE(sup.nextRestartAt().has_value());
  EXPECT_EQ(tickFor(5min), kNone);
}

class AlwaysRestartTest : public SupervisorTest {
 protected:
  AlwaysRestartTest() : SupervisorTest(alwaysPolicy()) {}
  static Policy alwaysPolicy() {
    Policy p;
    p.restart = RestartPolicy::kAlways;
    return p;
  }
};

TEST_F(AlwaysRestartTest, CleanExitRestartsWithoutCountingAsCrash) {
  bringUp();
  sup.onExited(0);
  EXPECT_EQ(sup.crashesInWindow(), 0);
  EXPECT_EQ(tickFor(1s), kSpawn);
}

TEST_F(AlwaysRestartTest, StopStillStops) {
  bringUp();
  sup.stop();
  sup.onExited(0);
  EXPECT_EQ(sup.state(), ToolState::kStopped);
  EXPECT_EQ(tickFor(5s), kNone);
}

// ---- Policy from manifest ---------------------------------------------------

TEST(SupervisorPolicy, FromManifest) {
  gompeifield::manifest::Manifest m;
  m.startupTimeout = 30s;
  m.shutdownTimeout = 2s;
  m.restart = RestartPolicy::kNever;
  const auto p = Policy::fromManifest(m);
  EXPECT_EQ(p.startupTimeout, 30s);
  EXPECT_EQ(p.shutdownTimeout, 2s);
  EXPECT_EQ(p.restart, RestartPolicy::kNever);
  EXPECT_EQ(p.heartbeatInterval, 1s);
  EXPECT_EQ(p.crashLoopLimit, 5);
}

TEST(SupervisorStateNames, MatchApi) {
  using gompeifield::supervisor::toString;
  EXPECT_EQ(toString(ToolState::kConfigError), "config-error");
  EXPECT_EQ(toString(ToolState::kStarting), "starting");
  EXPECT_EQ(toString(ToolState::kRegistering), "registering");
  EXPECT_EQ(toString(ToolState::kDisabled), "disabled");
}

}  // namespace
