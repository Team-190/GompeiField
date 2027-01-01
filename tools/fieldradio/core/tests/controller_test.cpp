#include "gompeifield/fieldradio/controller.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <thread>

#include "gompeifield/util/files.hpp"
#include "mock_router.hpp"
#include "temp_dir.hpp"

namespace gompeifield::fieldradio {
namespace {

using namespace std::chrono_literals;

class ControllerTest : public ::testing::Test {
 protected:
  gompeifield::testing::TempDir dir_;
  testing::MockRouter mock_{dir_.path()};
  std::vector<std::string> log_;
  Controller controller_{
      dir_.path(),
      [this](const std::string& line) { log_.push_back(line); },
      {.applyHoldoff = 50ms, .timeout = 2000ms, .teamAddress = testing::kTeamAddress}};
  const json field_ = json::parse(R"({"teams": [{"number": 190}]})");

  void SetUp() override {
    mock_.setState(factory());
    secrets(R"({"router": "router-password", "wifi": "go-gompei"})");
    controller_.configure(config(), field_);
  }

  static UciState factory() {
    UciState state =
        testing::stateFromFile(std::string(GF_FIELDRADIO_GOLDEN) + "/openwrt-factory.json");
    state["wireless"] = {{"radio0", {"wifi-device", {{"band", "5g"}}}}};
    return state;
  }
  void secrets(const std::string& text) {
    ASSERT_TRUE(util::writeFileAtomic(dir_.path() / "secrets.json", text, nullptr,
                                      util::FileAccess::kOwnerOnly));
  }
  json config() {
    json out = json::parse(R"({"wifi": {"radios": ["radio0"]}, "router": {},
                               "poll_interval_s": 0.001, "confirm_timeout_s": 10})");
    out["router"]["setup_address"] = testing::kSetupAddress;
    out["router"]["port"] = mock_.port();
    out["router"]["certificate_sha256"] = mock_.fingerprint();
    return out;
  }
  const Snapshot& now() const { return controller_.snapshot(); }
  void tick() {
    std::this_thread::sleep_for(2ms);  // past the poll interval
    controller_.tick();
  }
  // Ticks until a change has been confirmed or undone, and polled again.
  void finishApplying() {
    for (int i = 0; i < 400 && now().networkStatus == "applying"; ++i) {
      std::this_thread::sleep_for(10ms);
      controller_.tick();
    }
  }
  bool logged(const std::string& text) const {
    return std::ranges::any_of(
        log_, [&](const auto& line) { return line.find(text) != std::string::npos; });
  }
};

TEST_F(ControllerTest, SetsUpAFactoryRouterAndFollowsItToItsNewAddress) {
  tick();
  EXPECT_TRUE(now().routerUp);
  EXPECT_EQ(now().routerStatus, "connected");
  EXPECT_GT(now().pendingChanges, 10);
  EXPECT_NE(now().problem.find("apply it"), std::string::npos);

  const auto preview = controller_.applyNetwork(true);
  EXPECT_TRUE(preview.ok);
  EXPECT_EQ(static_cast<int>(preview.data["changes"].size()), now().pendingChanges);
  EXPECT_EQ(preview.data.to_string().find("go-gompei"), std::string::npos);
  EXPECT_EQ(mock_.calls("uci apply"), 0);

  const auto applied = controller_.applyNetwork(false);
  ASSERT_TRUE(applied.ok) << applied.message;
  EXPECT_EQ(now().networkStatus, "applying");
  controller_.tick();  // too soon to confirm
  EXPECT_FALSE(mock_.confirmed());
  EXPECT_EQ(controller_.applyNetwork(false).message, "still applying the last change");
  finishApplying();

  EXPECT_TRUE(mock_.confirmed());
  EXPECT_EQ(now().networkStatus, "applied");
  EXPECT_EQ(now().pendingChanges, 0);
  EXPECT_EQ(now().problem, "");
  EXPECT_TRUE(logged(std::string("at ") + testing::kTeamAddress));

  // Applying again changes nothing.
  const auto again = controller_.applyNetwork(false);
  EXPECT_EQ(again.message, "nothing to change");
  EXPECT_EQ(mock_.calls("uci apply"), 1);

  // A new name in the field config is one change.
  controller_.configure(
      config(), json::parse(R"({"teams": [{"number": 190, "network": {"ssid": "Gompei"}}]})"));
  const auto renamed = controller_.applyNetwork(true);
  EXPECT_EQ(renamed.message, "1 change to apply");
  EXPECT_EQ(renamed.data["changes"][0].as<std::string>(), "set wireless.gf_radio0: ssid='Gompei'");
}

TEST_F(ControllerTest, ReportsTheRouterUndoingAChange) {
  mock_.with([](auto& m) {
    m.vanishAfterApply = true;
    m.speedup = 20;  // the router gives up after 0.5 s, the tool after 10 s
  });
  // The tool gives up when its own deadline passes.
  json quick = config();
  quick["confirm_timeout_s"] = 1;
  controller_.configure(quick, field_);
  const auto before = mock_.state();
  ASSERT_TRUE(controller_.applyNetwork(false).ok);
  finishApplying();
  EXPECT_EQ(now().networkStatus, "undone by the router");
  EXPECT_NE(now().problem.find("went back to the old ones"), std::string::npos);
  EXPECT_EQ(mock_.state(), before);
  // Then it carries on.
  std::this_thread::sleep_for(60ms);
  controller_.tick();
  EXPECT_TRUE(now().routerUp);
}

TEST_F(ControllerTest, BacksUpAndRestores) {
  EXPECT_EQ(controller_.restore("").message, "there are no backups");
  const auto original = mock_.state();
  const auto saved = controller_.backup();
  ASSERT_TRUE(saved.ok) << saved.message;
  const auto name = saved.data["backup"].as<std::string>();
#ifndef _WIN32
  EXPECT_EQ(std::filesystem::status(dir_.path() / "backups" / (name + ".json")).permissions(),
            std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
#endif
  EXPECT_EQ(controller_.restore("").message, "the router already matches " + name);
  EXPECT_EQ(controller_.restore("../secrets").message, "there's no backup called ../secrets");

  std::this_thread::sleep_for(2ms);  // backups are named by the millisecond
  ASSERT_TRUE(controller_.applyNetwork(false).ok);
  finishApplying();
  const auto ours = mock_.state();
  std::this_thread::sleep_for(2ms);

  // Back to the factory settings, at the old address.
  ASSERT_TRUE(controller_.restore(name).ok);
  finishApplying();
  EXPECT_TRUE(mock_.confirmed());
  EXPECT_TRUE(diff(mock_.state(), original).empty());
  EXPECT_TRUE(logged(std::string("kept the new settings, at ") + testing::kSetupAddress));

  // Restoring saved a backup first, so the newest one undoes it.
  ASSERT_TRUE(controller_.restore("").ok);
  finishApplying();
  EXPECT_TRUE(diff(mock_.state(), ours).empty());

  std::ofstream(dir_.path() / "backups" / "router-9.json") << "{";
  EXPECT_EQ(controller_.restore("router-9").message, "the backup router-9 is damaged");
}

TEST_F(ControllerTest, ChangesNothingWithoutABackup) {
  std::ofstream(dir_.path() / "backups") << "in the way";
  const auto outcome = controller_.applyNetwork(false);
  EXPECT_FALSE(outcome.ok);
  EXPECT_NE(outcome.message.find("nothing was changed"), std::string::npos);
  EXPECT_EQ(mock_.calls("uci apply"), 0);
}

TEST_F(ControllerTest, WatchesTheUplinkClientsAndRobot) {
  ASSERT_TRUE(controller_.applyNetwork(false).ok);
  finishApplying();
  EXPECT_EQ(now().uplink.address, "203.0.113.7");
  EXPECT_FALSE(now().robotRadio);
  EXPECT_FALSE(now().robotController);

  mock_.with([](auto& m) {
    m.leases = 4;
    m.reachable["10.1.90.1"] = true;
    m.reachable["10.1.90.2"] = true;
    m.received += 10'000'000;
    m.sent += 1'000'000;
  });
  tick();
  EXPECT_EQ(now().clients, 4);
  EXPECT_TRUE(now().robotRadio);
  EXPECT_TRUE(now().robotController);
  EXPECT_NEAR(now().downloadMbps / now().uploadMbps, 10, 1e-6);

  mock_.with([](auto& m) { m.received = 5; });  // the counter started over
  tick();
  EXPECT_EQ(now().downloadMbps, 0);

  mock_.with([](auto& m) { m.uplinkUp = false; });
  tick();
  EXPECT_EQ(now().problem, "no internet uplink");
  EXPECT_FALSE(controller_.testUplink().ok);
  mock_.with([](auto& m) { m.reachable["openwrt.org"] = true; });
  EXPECT_TRUE(controller_.testUplink().ok);
}

TEST_F(ControllerTest, NoUplinkIsFineWhenNoneIsWanted) {
  json none = config();
  none["uplink"] = "none";
  controller_.configure(none, field_);
  ASSERT_TRUE(controller_.applyNetwork(false).ok);
  finishApplying();
  EXPECT_FALSE(now().uplink.up);
  EXPECT_EQ(now().problem, "");
}

TEST_F(ControllerTest, PollsNoMoreOftenThanAsked) {
  json slow = config();
  slow["poll_interval_s"] = 60;
  controller_.configure(slow, field_);
  tick();
  tick();
  EXPECT_EQ(mock_.calls("network.interface dump"), 1);
}

TEST_F(ControllerTest, SaysWhatToFix) {
  Controller fresh(dir_.path(), [](const std::string&) {});
  fresh.tick();
  EXPECT_EQ(fresh.applyNetwork(false).message, "waiting for the hub's config");

  controller_.configure(config(), json::parse(R"({"teams": []})"));
  controller_.tick();
  EXPECT_EQ(now().routerStatus, "not set up");
  EXPECT_NE(now().problem.find("0 teams"), std::string::npos);
  EXPECT_FALSE(controller_.backup().ok);

  controller_.configure(config(), field_);
  secrets("{}");
  tick();
  EXPECT_EQ(now().routerStatus, "not set up");
  EXPECT_NE(now().problem.find("no password called \"router\""), std::string::npos);

  secrets(R"({"router": "wrong", "wifi": "go-gompei"})");
  tick();
  EXPECT_EQ(now().routerStatus, "login refused");
  const auto lines = log_.size();
  tick();
  EXPECT_EQ(log_.size(), lines) << "the same problem is logged once";
  secrets(R"({"router": "router-password", "wifi": "go-gompei"})");
  tick();
  EXPECT_TRUE(now().routerUp);

  mock_.answerWith("luci-rpc getDHCPLeases", R"({"result": [9]})");
  tick();
  EXPECT_EQ(now().routerStatus, "error");
  mock_.answerWith("luci-rpc getDHCPLeases", "");

  json unpinned = config();
  unpinned["router"]["certificate_sha256"] = "";
  controller_.configure(unpinned, field_);
  tick();
  EXPECT_EQ(now().routerStatus, "not trusted");
  EXPECT_NE(now().problem.find(mock_.fingerprint()), std::string::npos);

  controller_.configure(config(), field_);
  mock_.stop();
  tick();
  EXPECT_EQ(now().routerStatus, "unreachable");
  EXPECT_FALSE(now().routerUp);
}

TEST(ControllerAddresses, LooksForTheRouterOnTheTeamsNetworkFirst) {
  // Without the test address, so 10.1.90.254: nothing answers there or at the
  // setup address, and the message names the last one tried.
  const gompeifield::testing::TempDir dir;
  ASSERT_TRUE(util::writeFileAtomic(dir.path() / "secrets.json", R"({"router": "x"})", nullptr,
                                    util::FileAccess::kOwnerOnly));
  Controller controller(dir.path(), [](const std::string&) {}, {.timeout = 100ms});
  controller.configure(
      json::parse(R"({"team": 190, "router": {"setup_address": "127.0.0.1", "port": 1}})"),
      json::parse("{}"));
  controller.tick();
  EXPECT_EQ(controller.snapshot().routerStatus, "unreachable");
  EXPECT_NE(controller.snapshot().problem.find("127.0.0.1"), std::string::npos);
}

}  // namespace
}  // namespace gompeifield::fieldradio
