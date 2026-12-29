// The C++ SDK against its FakeHub: registration, config, actions, health,
// logs, NT4, and every way run() can end.

#include "gompeifield/sdk/tool.hpp"

#include <gtest/gtest.h>
#include <httplib.h>
#include <networktables/MultiSubscriber.h>

#include <atomic>
#include <thread>

#include "gompeifield/sdk/geometry.hpp"
#include "gompeifield/sdk/testing/fake_hub.hpp"

namespace gompeifield::sdk {
namespace {

using testing::FakeHub;
using testing::waitUntil;
using namespace std::chrono_literals;

const std::filesystem::path kManifest =
    std::filesystem::path(GF_SDK_FIXTURES) / "sdk-test" / "gompeifield-tool.toml";

// Runs a tool on its own thread and joins it.
class Runner {
 public:
  explicit Runner(Tool& tool) : thread_([&tool, this] { code_ = tool.run(); }) {}
  ~Runner() { join(); }
  Runner(const Runner&) = delete;
  Runner& operator=(const Runner&) = delete;
  int join() {
    if (thread_.joinable()) {
      thread_.join();
    }
    return code_;
  }

 private:
  std::atomic<int> code_{-1};
  std::thread thread_;
};

class ToolTest : public ::testing::Test {
 protected:
  FakeHub hub_{{.manifest = kManifest}};
  Tool makeTool() { return Tool(hub_.environment(), {.manifest = kManifest}); }

  void TearDown() override {
    for (const auto& problem : hub_.problems()) {
      ADD_FAILURE() << "contract problem: " << problem;
    }
  }
};

TEST_F(ToolTest, RegistersConfiguresAndShutsDown) {
  auto tool = makeTool();
  std::atomic<int> configured{0};
  std::atomic<int> rate{0};
  std::atomic<bool> shutdownCalled{false};
  tool.onConfigure([&](const json& config, const json& field) {
    rate = config["rate"].as<int>();
    EXPECT_EQ(field["version"].as<int>(), 1);
    ++configured;
  });
  tool.onShutdown([&] { shutdownCalled = true; });
  Runner runner(tool);

  ASSERT_TRUE(hub_.waitForRegistration());
  ASSERT_TRUE(waitUntil([&] { return configured == 1; }));
  EXPECT_EQ(rate, 5);  // config.default.json
  ASSERT_TRUE(hub_.waitForHeartbeat("ok"));

  hub_.setConfig(json::parse(R"({"rate": 9})"));
  ASSERT_TRUE(waitUntil([&] { return configured == 2; }));
  EXPECT_EQ(rate, 9);

  hub_.shutdown();
  EXPECT_EQ(runner.join(), kExitOk);
  EXPECT_TRUE(shutdownCalled);
  EXPECT_TRUE(hub_.waitForDisconnect());
}

TEST_F(ToolTest, AnswersActions) {
  auto tool = makeTool();
  tool.action("echo", [](const json& params) { return ActionResult::success("echoed", params); });
  tool.action("boom", [](const json&) -> ActionResult { throw std::runtime_error("kaboom"); });
  EXPECT_THROW(tool.action("not-in-manifest", [](const json&) { return ActionResult{}; }),
               SdkError);
  Runner runner(tool);
  ASSERT_TRUE(hub_.waitForRegistration());

  const auto echo = hub_.callAction("echo", json::parse(R"({"n": 4})"));
  ASSERT_TRUE(echo.has_value());
  EXPECT_TRUE(echo->ok);
  EXPECT_EQ(echo->message, "echoed");
  EXPECT_EQ(echo->data["n"].as<int>(), 4);

  const auto boom = hub_.callAction("boom");
  ASSERT_TRUE(boom.has_value());
  EXPECT_FALSE(boom->ok);
  EXPECT_EQ(boom->message, "kaboom");

  const auto none = hub_.callAction("unhandled");
  ASSERT_TRUE(none.has_value());
  EXPECT_FALSE(none->ok);

  hub_.shutdown();
  EXPECT_EQ(runner.join(), kExitOk);
}

TEST_F(ToolTest, PublishesOnNt4OnlyAfterRegistering) {
  auto tool = makeTool();
  auto counter = tool.nt().publishInt("counter");
  auto pose = tool.nt().publishStruct<Pose2d>("pose");
  counter.Set(7);
  pose.Set(Pose2d::of(1, 2, 0.5));

  auto server = hub_.nt();
  auto seen = server.GetIntegerTopic("/GompeiField/sdk-test/counter").Subscribe(-1);
  auto seenPose = server.GetStructTopic<Pose2d>("/GompeiField/sdk-test/pose").Subscribe({});
  nt::MultiSubscriber schemas(server, {{"/.schema/"}});
  std::this_thread::sleep_for(300ms);
  EXPECT_EQ(seen.Get(), -1) << "published before registration";

  Runner runner(tool);
  ASSERT_TRUE(hub_.waitForRegistration());
  ASSERT_TRUE(waitUntil([&] { return seen.Get() == 7; }));
  ASSERT_TRUE(waitUntil([&] { return seenPose.Get().translation.y == 2; }));
  // AdvantageScope finds the schema on the server.
  EXPECT_TRUE(waitUntil([&] { return server.GetTopic("/.schema/struct:Pose2d").Exists(); }));

  hub_.shutdown();
  EXPECT_EQ(runner.join(), kExitOk);
}

TEST_F(ToolTest, PeriodicWorkRunsFromFirstConfigureUntilShutdown) {
  auto tool = makeTool();
  std::atomic<bool> configured{false};
  std::atomic<bool> tickedBeforeConfigure{false};
  std::atomic<int> ticks{0};
  tool.onConfigure([&](const json&, const json&) {
    std::this_thread::sleep_for(100ms);
    configured = true;
  });
  auto periodic = tool.every(20ms, [&] {
    if (!configured) {
      tickedBeforeConfigure = true;
    }
    ++ticks;
  });
  Runner runner(tool);
  ASSERT_TRUE(waitUntil([&] { return ticks >= 5; }));
  EXPECT_FALSE(tickedBeforeConfigure);

  periodic.setPeriod(1h);  // effectively paused after the next tick
  std::this_thread::sleep_for(60ms);
  const int frozen = ticks;
  std::this_thread::sleep_for(100ms);
  EXPECT_EQ(ticks, frozen);

  hub_.shutdown();
  EXPECT_EQ(runner.join(), kExitOk);
}

TEST_F(ToolTest, PeriodicWorkThatFallsBehindSkipsAhead) {
  auto tool = makeTool();
  std::atomic<int> slow{0};
  tool.every(1h, [] {});
  tool.every(30min, [] {});
  tool.every(2h, [] {});
  tool.every(5ms, [&] {
    std::this_thread::sleep_for(20ms);
    ++slow;
  });
  Runner runner(tool);
  EXPECT_TRUE(waitUntil([&] { return slow >= 3; }));
  hub_.shutdown();
  EXPECT_EQ(runner.join(), kExitOk);
}

TEST_F(ToolTest, SettingAPeriodThatCantBeSetDoesNothing) {
  Tool::Periodic periodic;
  periodic.setPeriod(1s);  // of nothing
  {
    auto tool = makeTool();
    periodic = tool.every(1h, [] {});
    periodic.setPeriod(0ms);
  }
  periodic.setPeriod(1s);  // the tool is gone
}

TEST_F(ToolTest, HealthAndLogsReachTheHub) {
  auto tool = makeTool();
  tool.log().info("before registering", json::parse(R"({"k": 1})"));
  tool.log().debug("debug line");
  tool.log().error("error line");
  tool.onConfigure([&](const json&, const json&) {
    tool.setHealth(Health::kDegraded, "camera 2 is dropping frames");
  });
  Runner runner(tool);
  ASSERT_TRUE(hub_.waitForLog("before registering"));
  ASSERT_TRUE(hub_.waitForHeartbeat("degraded"));
  bool sawReason = false;
  for (const auto& beat : hub_.heartbeats()) {
    sawReason = sawReason || beat.reason == "camera 2 is dropping frames";
  }
  EXPECT_TRUE(sawReason);
  const auto logs = hub_.logs();
  ASSERT_FALSE(logs.empty());
  EXPECT_EQ(logs.front().level, "info");
  EXPECT_EQ(logs.front().fields["k"].as<int>(), 1);
  tool.setHealth(Health::kOk, "ignored");
  ASSERT_TRUE(hub_.waitForHeartbeat("ok"));

  hub_.shutdown();
  EXPECT_EQ(runner.join(), kExitOk);
}

TEST_F(ToolTest, ConfigErrorExits78) {
  auto tool = makeTool();
  tool.onConfigure([](const json& config, const json&) {
    if (config["rate"].as<int>() > 6) {
      throw ConfigError("rate too high for this camera");
    }
  });
  Runner runner(tool);
  ASSERT_TRUE(hub_.waitForRegistration());
  hub_.setConfig(json::parse(R"({"rate": 60})"));
  EXPECT_EQ(runner.join(), kExitConfigError);
  EXPECT_TRUE(hub_.waitForLog("rate too high"));
}

TEST_F(ToolTest, ThrowingConfigureIsACrash) {
  auto tool = makeTool();
  tool.onConfigure([](const json&, const json&) { throw std::runtime_error("no camera"); });
  Runner runner(tool);
  EXPECT_EQ(runner.join(), kExitFailure);
  EXPECT_TRUE(hub_.waitForLog("configure failed: no camera"));
}

TEST_F(ToolTest, ThrowingShutdownHandlerIsLogged) {
  auto tool = makeTool();
  tool.onShutdown([] { throw std::runtime_error("stuck motor"); });
  Runner runner(tool);
  ASSERT_TRUE(hub_.waitForRegistration());
  hub_.shutdown();
  EXPECT_EQ(runner.join(), kExitOk);
  EXPECT_TRUE(hub_.waitForLog("shutdown handler failed: stuck motor"));
}

TEST_F(ToolTest, CanBeMovedButRunOnlyOnce) {
  auto first = makeTool();
  Tool tool(std::move(first));
  tool = makeTool();
  EXPECT_EQ(tool.environment().toolId, "sdk-test");
  EXPECT_EQ(tool.dataDir(), hub_.environment().dataDir);
  EXPECT_THROW(tool.every(0ms, [] {}), SdkError);
  EXPECT_FALSE(tool.stopping());
  tool.setHealth(Health::kError, "camera 1 is gone");
  Runner runner(tool);
  ASSERT_TRUE(hub_.waitForRegistration());
  EXPECT_TRUE(hub_.waitForHeartbeat("error"));
  hub_.shutdown();
  EXPECT_EQ(runner.join(), kExitOk);
  EXPECT_TRUE(tool.stopping());
  EXPECT_THROW(tool.run(), SdkError);
  ::testing::internal::CaptureStderr();
  tool.log().info("after the end");  // nobody to send it to
  EXPECT_EQ(::testing::internal::GetCapturedStderr(), "[info] after the end\n");
}

TEST_F(ToolTest, LogsBelowTheLevelStayHere) {
  auto env = hub_.environment();
  env.logLevel = LogLevel::kWarn;
  Tool tool(env, {.manifest = kManifest});
  tool.log().info("quiet");
  tool.log().warn("loud");
  Runner runner(tool);
  EXPECT_TRUE(hub_.waitForLog("loud"));
  EXPECT_FALSE(hub_.waitForLog("quiet", 0ms));
  hub_.shutdown();
  EXPECT_EQ(runner.join(), kExitOk);
}

TEST_F(ToolTest, RequestStopFromACallback) {
  auto tool = makeTool();
  tool.action("echo", [&](const json&) {
    tool.requestStop(5);
    tool.requestStop(6);  // too late: the first reason to stop is the one kept
    return ActionResult::success();
  });
  Runner runner(tool);
  ASSERT_TRUE(hub_.waitForRegistration());
  (void)hub_.callAction("echo");
  EXPECT_EQ(runner.join(), 5);
}

TEST_F(ToolTest, ThrowingPeriodicWorkIsACrash) {
  auto tool = makeTool();
  tool.every(10ms, [] { throw std::runtime_error("sensor unplugged"); });
  Runner runner(tool);
  EXPECT_EQ(runner.join(), kExitFailure);
  EXPECT_TRUE(hub_.waitForLog("sensor unplugged"));
}

// A server that answers a tool's registration with exactly these messages.
class ScriptedHub {
 public:
  explicit ScriptedHub(std::vector<std::string> answers, bool hangsUp = false) {
    server_.WebSocket("/api/v1/ws", [answers = std::move(answers), hangsUp](
                                        const httplib::Request&, httplib::ws::WebSocket& ws) {
      std::string text;
      if (ws.read(text) != httplib::ws::ReadResult::Text) {
        return;
      }
      for (const auto& answer : answers) {
        ws.send(answer);
      }
      if (hangsUp) {
        return;
      }
      while (ws.read(text) == httplib::ws::ReadResult::Text) {
      }
    });
    port_ = server_.bind_to_any_port("127.0.0.1");
    thread_ = std::thread([this] { server_.listen_after_bind(); });
    server_.wait_until_ready();
  }
  ~ScriptedHub() {
    server_.stop();
    thread_.join();
  }
  [[nodiscard]] std::string url() const { return "http://127.0.0.1:" + std::to_string(port_); }

 private:
  httplib::Server server_;
  int port_ = 0;
  std::thread thread_;
};

TEST(ToolErrors, GivesUpWhenTheHubNeverAnswers) {
  FakeHub fake({.manifest = kManifest});
  ScriptedHub silent({});
  auto env = fake.environment();
  env.hubUrl = silent.url();
  Tool tool(env, {.manifest = kManifest, .registerTimeout = 150ms});
  tool.log().warn("never sent");
  ::testing::internal::CaptureStderr();
  EXPECT_EQ(tool.run(), kExitFailure);
  const auto shown = ::testing::internal::GetCapturedStderr();
  EXPECT_NE(shown.find("didn't accept the registration in time"), std::string::npos) << shown;
  EXPECT_NE(shown.find("[warn] never sent"), std::string::npos) << shown;
}

TEST(ToolErrors, IgnoresWhatItCantRead) {
  FakeHub fake({.manifest = kManifest});
  ScriptedHub odd({"not json", R"({"type": "registered"})", R"({"type": "event"})",
                   R"({"type": "configure"})", R"({"type": "configure", "config": {}})",
                   R"({"type": "action.call", "call_id": "c1", "action": "echo"})",
                   R"({"type": "shutdown"})"});
  auto env = fake.environment();
  env.hubUrl = odd.url();
  Tool tool(env, {.manifest = kManifest});
  int configured = 0;
  int called = 0;
  tool.onConfigure([&](const json& config, const json& field) {
    EXPECT_TRUE(config.is_object() && config.empty());
    EXPECT_TRUE(field.is_object() && field.empty());
    ++configured;
  });
  tool.action("echo", [&](const json& params) {
    EXPECT_TRUE(params.is_object() && params.empty());
    ++called;
    return ActionResult::success("", json(5));  // data that isn't an object is left out
  });
  EXPECT_EQ(tool.run(), kExitOk);
  EXPECT_EQ(configured, 2);
  EXPECT_EQ(called, 1);
}

TEST(ToolErrors, SaysSoWhenTheHubHangsUp) {
  FakeHub fake({.manifest = kManifest});
  ScriptedHub rude({R"({"type": "registered"})"}, true);
  auto env = fake.environment();
  env.hubUrl = rude.url();
  Tool tool(env, {.manifest = kManifest});
  ::testing::internal::CaptureStderr();
  EXPECT_EQ(tool.run(), kExitFailure);
  EXPECT_NE(::testing::internal::GetCapturedStderr().find("the hub closed the control channel"),
            std::string::npos);
}

TEST(ToolErrors, LosingTheHubIsAFailure) {
  int code = -1;
  {
    auto hub = std::make_unique<FakeHub>(testing::FakeHubOptions{.manifest = kManifest});
    Tool tool(hub->environment(), {.manifest = kManifest});
    std::thread runner([&] { code = tool.run(); });
    ASSERT_TRUE(hub->waitForRegistration());
    hub.reset();  // the hub goes away without a shutdown
    runner.join();
  }
  EXPECT_EQ(code, kExitFailure);
}

TEST(ToolErrors, WrongTokenOrNoHub) {
  FakeHub hub({.manifest = kManifest});
  auto env = hub.environment();
  env.token = "wrong";
  Tool rejected(env, {.manifest = kManifest, .registerTimeout = 2s});
  EXPECT_EQ(rejected.run(), kExitFailure);

  env = hub.environment();
  env.hubUrl = "http://127.0.0.1:1";
  Tool unreachable(env, {.manifest = kManifest});
  EXPECT_EQ(unreachable.run(), kExitFailure);
}

TEST(ToolErrors, ManifestMustMatchTheLaunch) {
  FakeHub hub({.manifest = kManifest});
  auto env = hub.environment();
  env.toolId = "someone-else";
  EXPECT_THROW(Tool(env, {.manifest = kManifest}), SdkError);
  EXPECT_THROW(Tool(hub.environment(), {.manifest = "missing.toml"}), SdkError);
}

}  // namespace
}  // namespace gompeifield::sdk
