// The C++ SDK against its FakeHub: registration, config, actions, health,
// logs, NT4, and every way run() can end.

#include "gompeifield/sdk/tool.hpp"

#include <gtest/gtest.h>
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

TEST_F(ToolTest, HealthAndLogsReachTheHub) {
  auto tool = makeTool();
  tool.log().info("before registering", json::parse(R"({"k": 1})"));
  tool.log().debug("debug line");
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

TEST_F(ToolTest, RequestStopFromACallback) {
  auto tool = makeTool();
  tool.action("echo", [&](const json&) {
    tool.requestStop(5);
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
