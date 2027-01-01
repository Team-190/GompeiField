// Field Radio's contract test: the built tool under the real hub, setting up a
// stand-in router (mock_router.hpp). The real OpenWrt is in tests/fieldradio.

#include <networktables/MultiSubscriber.h>
#include <networktables/NetworkTableInstance.h>
#include <networktables/StringTopic.h>

#include <map>
#include <string>

#include "gompeifield/fieldradio/render.hpp"
#include "gompeifield/sdk/manifest.hpp"
#include "hub_harness.hpp"
#include "mock_router.hpp"

namespace gompeifield::testing {
namespace {

constexpr const char* kTool = "/api/v1/tools/fieldradio";

class FieldRadioContract : public HubFixture {
 protected:
  void SetUp() override {
    HubFixture::SetUp();
    router_ = std::make_unique<fieldradio::testing::MockRouter>(root());
    router_->setState(fieldradio::testing::stateFromFile(std::string(GF_FIELDRADIO_GOLDEN) +
                                                         "/openwrt-factory.json"));
    installDirectory(GF_FIELDRADIO);
    setPassword();
    startHub({"--action-timeout-ms", "10000"});
    login();
    ntClient_ = nt::NetworkTableInstance::Create();
    ntClient_.SetServer("127.0.0.1", static_cast<unsigned int>(ntPort()));
    ntClient_.StartClient4("contract-test");
  }
  void TearDown() override {
    nt::NetworkTableInstance::Destroy(ntClient_);
    HubFixture::TearDown();
  }
  json act(const std::string& action, const std::string& params = "{}") {
    const auto reply = request("POST", std::string(kTool) + "/actions/" + action, params);
    EXPECT_EQ(reply.status, 200) << reply.body.to_string();
    return reply.body;
  }

  std::unique_ptr<fieldradio::testing::MockRouter> router_;
  nt::NetworkTableInstance ntClient_;
};

TEST_F(FieldRadioContract, SaysWhatIsMissingThenSetsUpARouter) {
  // Not "running": it registers as that, then sees that it has no team.
  ASSERT_TRUE(waitForState("fieldradio", "degraded", 20s));

  auto router = ntClient_.GetStringTopic("/GompeiField/fieldradio/router/status").Subscribe("");
  auto network = ntClient_.GetStringTopic("/GompeiField/fieldradio/network/status").Subscribe("");
  EXPECT_TRUE(waitUntil([&] { return router.Get() == "not set up"; })) << router.Get();
  EXPECT_FALSE(act("apply-network")["ok"].as<bool>());

  json config = json::parse(R"({"team": 190, "wifi": {"radios": []}, "poll_interval_s": 1})");
  config["router"]["setup_address"] = fieldradio::testing::kSetupAddress;
  config["router"]["port"] = router_->port();
  config["router"]["certificate_sha256"] = router_->fingerprint();
  ASSERT_EQ(request("PUT", std::string(kTool) + "/config", config.to_string()).status, 200);
  ASSERT_TRUE(util::writeFileAtomic(dataDir() / "tools" / "fieldradio" / "data" / "secrets.json",
                                    R"({"router": "router-password"})", nullptr,
                                    util::FileAccess::kOwnerOnly));
  EXPECT_TRUE(waitUntil([&] { return router.Get() == "connected"; }, 20s)) << router.Get();
  EXPECT_NE(network.Get().find("to apply"), std::string::npos) << network.Get();

  const auto preview = act("apply-network", R"({"preview": true})");
  EXPECT_TRUE(preview["ok"].as<bool>());
  EXPECT_GT(preview["data"]["changes"].size(), 10U);
  EXPECT_EQ(router_->calls("uci apply"), 0);

  EXPECT_TRUE(act("backup-router")["ok"].as<bool>());
  EXPECT_NE(act("restore-router")["message"].as<std::string>().find("already matches"),
            std::string::npos);
  EXPECT_FALSE(act("test-uplink")["ok"].as<bool>());

  // A router that already has these settings: nothing left to complain about.
  config["router"]["setup_address"] = fieldradio::testing::kTeamAddress;
  router_->setState(
      fieldradio::render(fieldradio::parseConfig(config, json::parse("{}")), "", router_->state()));
  ASSERT_EQ(request("PUT", std::string(kTool) + "/config", config.to_string()).status, 200);
  EXPECT_TRUE(waitUntil([&] { return network.Get() == "applied"; }, 20s)) << network.Get();
  EXPECT_TRUE(waitForState("fieldradio", "running", 20s));

  // What's on the wire is exactly what the manifest declares.
  const auto manifest =
      sdk::ManifestInfo::load(std::filesystem::path(GF_FIELDRADIO) / "gompeifield-tool.toml");
  nt::MultiSubscriber all(ntClient_, {{"/GompeiField/fieldradio/"}});
  std::map<std::string, std::string> published;
  EXPECT_TRUE(waitUntil([&] {
    published.clear();
    for (const auto& info : ntClient_.GetTopicInfo("/GompeiField/fieldradio/")) {
      published[info.name] = info.type_str;
    }
    return published == manifest.publishes;
  })) << published.size()
      << " topics";

  ASSERT_EQ(request("POST", std::string(kTool) + "/stop").status, 202);
  ASSERT_TRUE(waitForState("fieldradio", "stopped", 20s));
  EXPECT_TRUE(waitUntil([&] { return logsContain("fieldradio", "process exited with code 0"); }));
}

}  // namespace
}  // namespace gompeifield::testing
