#include "gompeifield/fieldradio/uci.hpp"

#include <gtest/gtest.h>

namespace gompeifield::fieldradio {
namespace {

using Kind = Change::Kind;
using List = std::vector<std::string>;

TEST(Uci, NoChangesBetweenEqualStates) {
  const UciState state{{"network", {{"lan", {"interface", {{"proto", "static"}}}}}}};
  EXPECT_TRUE(diff(state, state).empty());
  EXPECT_TRUE(diff({}, {}).empty());
  EXPECT_TRUE(diff({}, {{"wireless", {}}}).empty());
}

TEST(Uci, ChangesOnlyWhatDiffersAndRemovesFirst) {
  const UciState current{{"network",
                          {{"lan", {"interface", {{"proto", "static"}, {"mtu", "1400"}}}},
                           {"old", {"interface", {}}},
                           {"odd", {"device", {}}}}}};
  const UciState wanted{{"network",
                         {{"lan", {"interface", {{"proto", "dhcp"}, {"device", "eth0"}}}},
                          {"odd", {"interface", {{"proto", "none"}}}}}},
                        {"dhcp", {{"lan", {"dhcp", {{"ports", List{"a", "b"}}}}}}}};
  const std::vector<Change> expected{
      {Kind::kRemoveOptions, "network", "lan", "", {{"mtu", "1400"}}},
      {Kind::kRemoveSection, "network", "odd", "device", {}},
      {Kind::kRemoveSection, "network", "old", "interface", {}},
      {Kind::kSet, "network", "lan", "", {{"proto", "dhcp"}, {"device", "eth0"}}},
      {Kind::kAdd, "network", "odd", "interface", {{"proto", "none"}}},
      {Kind::kAdd, "dhcp", "lan", "dhcp", {{"ports", List{"a", "b"}}}},
  };
  EXPECT_EQ(diff(current, wanted), expected);
}

TEST(Uci, AnonymousSectionsMatchByContent) {
  const Section ping{"rule", {{"name", "ping"}}, true};
  const Section renew{"rule", {{"name", "renew"}}, true};
  // Same rules, other names: the router numbers them by position.
  EXPECT_TRUE(diff({{"firewall", {{"cfg01", ping}, {"cfg02", renew}}}},
                   {{"firewall", {{"cfg01", renew}, {"cfg02", ping}}}})
                  .empty());
  // Two equal ones need two matches.
  const auto changes =
      diff({{"firewall", {{"cfg01", ping}}}}, {{"firewall", {{"a", ping}, {"b", ping}}}});
  ASSERT_EQ(changes.size(), 1U);
  EXPECT_EQ(changes[0], (Change{Kind::kAdd, "firewall", "", "rule", {{"name", "ping"}}}));
}

TEST(Uci, DescribesChangesWithoutPasswords) {
  EXPECT_EQ(describe({Kind::kAdd,
                      "wireless",
                      "gf_radio0",
                      "wifi-iface",
                      {{"key", "go-gompei"}, {"ssid", "GF-190"}}}),
            "add wireless.gf_radio0 (wifi-iface): key=(hidden), ssid='GF-190'");
  EXPECT_EQ(describe({Kind::kAdd, "firewall", "", "rule", {{"src_ip", List{"a", "b"}}}}),
            "add firewall.(unnamed) (rule): src_ip='a' 'b'");
  EXPECT_EQ(describe({Kind::kSet, "network", "lan", "", {{"proto", "dhcp"}}}),
            "set network.lan: proto='dhcp'");
  EXPECT_EQ(describe({Kind::kRemoveOptions, "network", "lan", "", {{"mtu", "1400"}}}),
            "clear network.lan: mtu='1400'");
  EXPECT_EQ(describe({Kind::kRemoveSection, "network", "lan", "interface", {}}),
            "remove network.lan (interface)");
}

TEST(Uci, ReadsAndWritesTheRoutersJson) {
  const json values = json::parse(R"({
    "lan": {".name": "lan", ".type": "interface", ".anonymous": false, "proto": "static"},
    "cfg01": {".name": "cfg01", ".type": "device", ".anonymous": true, "ports": ["a", "b"]}
  })");
  const Package package = packageFromUbus(values);
  EXPECT_EQ(package.at("lan"), (Section{"interface", {{"proto", "static"}}, false}));
  EXPECT_EQ(package.at("cfg01"), (Section{"device", {{"ports", List{"a", "b"}}}, true}));
  EXPECT_EQ(packageToUbus(package), values);
}

}  // namespace
}  // namespace gompeifield::fieldradio
