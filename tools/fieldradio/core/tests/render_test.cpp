// The rendered router settings against golden files. After a change on
// purpose, run with GF_UPDATE_GOLDEN=1 and review the difference in git.

#include "gompeifield/fieldradio/render.hpp"

#include <gtest/gtest.h>

#include <cstdlib>

#include "gompeifield/util/files.hpp"
#include "mock_router.hpp"

namespace gompeifield::fieldradio {
namespace {

const std::filesystem::path kGolden = GF_FIELDRADIO_GOLDEN;
constexpr const char* kPassword = "go-gompei";

// OpenWrt 25.12's settings on a fresh install, plus two radios.
UciState factory() {
  UciState state = testing::stateFromFile(kGolden / "openwrt-factory.json");
  state["wireless"] = {
      {"radio0", {"wifi-device", {{"type", "mac80211"}, {"band", "2g"}, {"disabled", "1"}}}},
      {"radio1", {"wifi-device", {{"type", "mac80211"}, {"band", "5g"}, {"disabled", "1"}}}},
      {"default_radio0", {"wifi-iface", {{"device", "radio0"}, {"ssid", "OpenWrt"}}}}};
  return state;
}

Config configFor(const std::string& text) {
  return parseConfig(json::parse(text), json::parse(R"({"teams": [{"number": 190}]})"));
}

void expectGolden(const UciState& state, const std::string& name) {
  json all(jsoncons::json_object_arg);
  for (const auto& [package, sections] : state) {
    all[package] = packageToUbus(sections);
  }
  std::string text;
  all.dump_pretty(text);
  text += "\n";
  const auto file = kGolden / (name + ".json");
  if (std::getenv("GF_UPDATE_GOLDEN") != nullptr) {
    ASSERT_TRUE(util::writeFileAtomic(file, text));
  }
  const auto golden = util::readFile(file);
  ASSERT_TRUE(golden) << file;
  EXPECT_EQ(json::parse(*golden), all) << "now:\n" << text;
}

TEST(Render, OneTeamWithWifiAndUplink) {
  expectGolden(render(configFor("{}"), kPassword, factory()), "one-team");
}

TEST(Render, WiredWithoutUplinkAndWithAFixedHub) {
  expectGolden(render(configFor(R"({
      "uplink": "none", "wifi": {"radios": []}, "addresses": {"hub_mac": "02:00:00:00:01:90"},
      "ports": {"team": ["eth0", "eth2"], "uplink": "eth1"}})"),
                      "", factory()),
               "wired-no-uplink");
}

TEST(Render, OneRadioWithWpa2) {
  const auto state = render(configFor(R"({"wifi": {"radios": ["radio1"], "allow_wpa2": true}})"),
                            kPassword, factory());
  const Package& wireless = state.at("wireless");
  EXPECT_EQ(wireless.at("radio0").options.at("disabled"), Value("1"));
  EXPECT_EQ(wireless.at("radio1").options.at("disabled"), Value("0"));
  EXPECT_EQ(wireless.at("gf_radio1").options.at("encryption"), Value("sae-mixed"));
  EXPECT_FALSE(wireless.contains("gf_radio0"));
}

TEST(Render, RenderingItsOwnResultChangesNothing) {
  const auto once = render(configFor("{}"), kPassword, factory());
  EXPECT_TRUE(diff(once, render(configFor("{}"), kPassword, once)).empty());
}

TEST(Render, AnEmptyRouterGetsTheSameNetwork) {
  const auto state = render(configFor(R"({"wifi": {"radios": []}})"), "", {});
  EXPECT_TRUE(state.at("network").contains(kTeamInterface));
  EXPECT_TRUE(state.at("wireless").empty());
}

TEST(Render, RefusesWifiThatCantWork) {
  EXPECT_THROW(render(configFor("{}"), "short", factory()), SetupError);
  EXPECT_THROW(render(configFor("{}"), std::string(64, 'x'), factory()), SetupError);
  EXPECT_THROW(render(configFor(R"({"wifi": {"radios": ["radio7"]}})"), kPassword, factory()),
               SetupError);
}

}  // namespace
}  // namespace gompeifield::fieldradio
