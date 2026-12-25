// Contract tests: each build of hello-field (C++ SDK, Python SDK) under the
// real hub, over HTTPS, checked from the outside the way a dashboard and
// AdvantageScope see it. The same test body runs for every build, so the two
// SDKs can't drift apart.

#include <networktables/IntegerTopic.h>
#include <networktables/MultiSubscriber.h>
#include <networktables/NetworkTableInstance.h>
#include <networktables/StructTopic.h>

#include <cmath>
#include <map>
#include <string>
#include <vector>

#include "gompeifield/sdk/geometry.hpp"
#include "gompeifield/sdk/manifest.hpp"
#include "hub_harness.hpp"

namespace gompeifield::testing {
namespace {

constexpr double kCenterX = 8.27;
constexpr double kCenterY = 4.035;

struct Build {
  std::string name;
  std::filesystem::path dir;
  std::vector<std::string> hubArgs;
};

std::vector<Build> builds() {
  std::vector<Build> out{{"cpp", GF_HELLO_FIELD_CPP, {}}};
#ifdef GF_HELLO_FIELD_PYTHON
  out.push_back({"python",
                 GF_HELLO_FIELD_PYTHON,
                 {"--python", GF_PYTHON_EXE, "--python-path", GF_PYTHON_SDK_SRC}});
#endif
  return out;
}

class HelloFieldContract : public HubFixture, public ::testing::WithParamInterface<Build> {
 protected:
  void SetUp() override {
    HubFixture::SetUp();
    installDirectory(GetParam().dir);
    setPassword();
    startHub(GetParam().hubArgs);
    login();
    ntClient_ = nt::NetworkTableInstance::Create();
    ntClient_.SetServer("127.0.0.1", static_cast<unsigned int>(ntPort()));
    ntClient_.StartClient4("contract-test");
  }

  void TearDown() override {
    nt::NetworkTableInstance::Destroy(ntClient_);
    HubFixture::TearDown();
  }

  // The hub's own view of the tool, for failure messages.
  std::string describe() {
    const auto reply = get("/api/v1/tools/hello-field");
    std::string text;
    reply.body.dump(text);
    return text;
  }

  double distanceFromCenter(const sdk::Pose2d& pose) const {
    return std::hypot(pose.translation.x - kCenterX, pose.translation.y - kCenterY);
  }

  nt::NetworkTableInstance ntClient_;
};

TEST_P(HelloFieldContract, RunsOverHttpsAndPublishesExactlyItsManifest) {
#ifdef GOMPEIFIELD_HAS_TLS
  ASSERT_EQ(scheme(), "https");
#else
  ASSERT_EQ(scheme(), "http");  // built with GOMPEIFIELD_TLS=OFF
#endif
  // Getting to running means the SDK verified the hub's certificate, its
  // registration (manifest hash, sdk version) was accepted, and heartbeats flow.
  ASSERT_TRUE(waitForState("hello-field", "running", 20s)) << describe();

  nt::MultiSubscriber all(ntClient_, {{"/GompeiField/hello-field/"}});
  auto counter = ntClient_.GetIntegerTopic("/GompeiField/hello-field/counter").Subscribe(-1);
  auto pose = ntClient_.GetStructTopic<sdk::Pose2d>("/GompeiField/hello-field/pose").Subscribe({});
  ASSERT_TRUE(waitUntil([&] { return counter.Get() > 0 && pose.Get().translation.x != 0; }))
      << "no NT values from the tool";
  std::this_thread::sleep_for(500ms);

  // What's on the wire is exactly what the manifest declares.
  const auto manifest = sdk::ManifestInfo::load(GetParam().dir / "gompeifield-tool.toml");
  std::map<std::string, std::string> published;
  for (const auto& info : ntClient_.GetTopicInfo("/GompeiField/hello-field/")) {
    published[info.name] = info.type_str;
  }
  EXPECT_EQ(published, manifest.publishes);
  // ... and the schemas AdvantageScope needs to decode the pose are there.
  nt::MultiSubscriber schemas(ntClient_, {{"/.schema/"}});
  EXPECT_TRUE(waitUntil([&] {
    return ntClient_.GetTopic("/.schema/struct:Pose2d").Exists() &&
           ntClient_.GetTopic("/.schema/struct:Translation2d").Exists() &&
           ntClient_.GetTopic("/.schema/struct:Rotation2d").Exists();
  }));

  // Default config: 10 Hz, radius 2 m around the field center.
  EXPECT_NEAR(distanceFromCenter(pose.Get()), 2.0, 1e-6);
  const auto before = counter.Get();
  std::this_thread::sleep_for(1s);
  const auto perSecond = counter.Get() - before;
  EXPECT_GE(perSecond, 5) << "expected about 10 updates a second";
  EXPECT_LE(perSecond, 15) << "expected about 10 updates a second";
  EXPECT_TRUE(logsContain("hello-field", "configured"));
}

TEST_P(HelloFieldContract, FollowsConfigLive) {
  ASSERT_TRUE(waitForState("hello-field", "running", 20s)) << describe();
  auto counter = ntClient_.GetIntegerTopic("/GompeiField/hello-field/counter").Subscribe(-1);
  auto pose = ntClient_.GetStructTopic<sdk::Pose2d>("/GompeiField/hello-field/pose").Subscribe({});

  // The hub checks the manifest's config schema before the tool sees anything.
  EXPECT_EQ(
      request("PUT", "/api/v1/tools/hello-field/config", R"({"publish_rate_hz": 500})").status,
      422);

  const auto ok = request("PUT", "/api/v1/tools/hello-field/config",
                          R"({"publish_rate_hz": 50, "fake_pose_radius_m": 0.5})");
  ASSERT_EQ(ok.status, 200);
  EXPECT_TRUE(waitUntil([&] { return std::abs(distanceFromCenter(pose.Get()) - 0.5) < 1e-6; }))
      << "radius didn't follow the config";
  const auto before = counter.Get();
  std::this_thread::sleep_for(1s);
  EXPECT_GE(counter.Get() - before, 30) << "rate didn't follow the config (50 Hz)";
  EXPECT_EQ(get("/api/v1/tools/hello-field").body["state"].as<std::string>(), "running")
      << "a config change must not restart the tool";
}

TEST_P(HelloFieldContract, ResetCounterAction) {
  ASSERT_TRUE(waitForState("hello-field", "running", 20s)) << describe();
  auto counter = ntClient_.GetIntegerTopic("/GompeiField/hello-field/counter").Subscribe(-1);
  ASSERT_TRUE(waitUntil([&] { return counter.Get() >= 10; }));

  const auto reply = request("POST", "/api/v1/tools/hello-field/actions/reset-counter", "{}");
  ASSERT_EQ(reply.status, 200);
  EXPECT_TRUE(reply.body["ok"].as<bool>());
  EXPECT_EQ(reply.body["message"].as<std::string>(), "counter reset");
  EXPECT_GE(reply.body["data"]["previous"].as<std::int64_t>(), 10);
  EXPECT_TRUE(waitUntil([&] { return counter.Get() < 5; })) << "counter didn't reset";
}

TEST_P(HelloFieldContract, StopsCleanlyOnShutdown) {
  ASSERT_TRUE(waitForState("hello-field", "running", 20s)) << describe();
  const auto pid = get("/api/v1/tools/hello-field").body["pid"].as<long>();
  ASSERT_EQ(request("POST", "/api/v1/tools/hello-field/stop").status, 202);
  ASSERT_TRUE(waitForState("hello-field", "stopped", 10s)) << describe();
  // It left on the shutdown message, within shutdown_timeout, not by force.
  EXPECT_TRUE(waitUntil([&] { return logsContain("hello-field", "process exited with code 0"); }));
  EXPECT_TRUE(logsContain("hello-field", "shutting down"));
  EXPECT_FALSE(platform::processExists(pid));

  // And comes back on start.
  ASSERT_EQ(request("POST", "/api/v1/tools/hello-field/start").status, 202);
  EXPECT_TRUE(waitForState("hello-field", "running", 20s)) << describe();
}

INSTANTIATE_TEST_SUITE_P(Builds, HelloFieldContract, ::testing::ValuesIn(builds()),
                         [](const ::testing::TestParamInfo<Build>& param) {
                           return param.param.name;
                         });

#ifdef GF_HELLO_FIELD_PYTHON_BUNDLE
// The Python build, as a bundle, over the C++ one: it takes over, then
// removing it brings the C++ one back.
class HelloFieldBundle : public HubFixture {};

TEST_F(HelloFieldBundle, ThePythonBundleOverridesTheCppBuildUntilRemoved) {
  installDirectory(GF_HELLO_FIELD_CPP);
  setPassword();
  startHub(
      {"--python", GF_PYTHON_EXE, "--python-path", GF_PYTHON_SDK_SRC, "--probation-ms", "500"});
  login();
  ASSERT_TRUE(waitForState("hello-field", "running", 20s));
  const auto cppPid = get("/api/v1/tools/hello-field").body["pid"].as<long>();

  const auto bytes = util::readFile(GF_HELLO_FIELD_PYTHON_BUNDLE);
  ASSERT_TRUE(bytes);
  const auto reply = upload(*bytes);
  ASSERT_EQ(reply.status, 202) << reply.body.to_string();
  EXPECT_TRUE(waitUntil(
      [&] {
        const auto d = get("/api/v1/tools/hello-field").body;
        return d["source"].as<std::string>() == "bundle" &&
               d["state"].as<std::string>() == "running" && !d["on_probation"].as<bool>();
      },
      30s));
  const auto detail = get("/api/v1/tools/hello-field").body;
  EXPECT_NE(detail["pid"].as<long>(), cppPid);
  EXPECT_EQ(detail["manifest"]["run"]["runtime"].as<std::string>(), "python");
  EXPECT_TRUE(detail["last_rollback"].is_null());

  ASSERT_EQ(request("DELETE", "/api/v1/tools/hello-field").status, 202);
  EXPECT_TRUE(waitUntil(
      [&] {
        const auto d = get("/api/v1/tools/hello-field").body;
        return d["source"].as<std::string>() == "folder" &&
               d["state"].as<std::string>() == "running";
      },
      30s));
}
#endif

}  // namespace
}  // namespace gompeifield::testing
