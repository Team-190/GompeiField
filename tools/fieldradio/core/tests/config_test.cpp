#include "gompeifield/fieldradio/config.hpp"

#include <gtest/gtest.h>

#include "gompeifield/util/files.hpp"
#include "temp_dir.hpp"

namespace gompeifield::fieldradio {
namespace {

using gompeifield::testing::TempDir;

const json kOneTeam = json::parse(R"({"teams": [{"number": 190}]})");

std::string problemWith(const std::string& config, const json& field = kOneTeam) {
  try {
    parseConfig(json::parse(config), field);
  } catch (const SetupError& e) {
    return e.what();
  }
  return {};
}

TEST(FieldRadioConfig, AnEmptyConfigMeansTheDefaultFile) {
  const auto file = util::readFile(std::string(GF_FIELDRADIO_DIR) + "/config.default.json");
  ASSERT_TRUE(file);
  for (const auto& text : {std::string("{}"), *file}) {
    const Config config = parseConfig(json::parse(text), kOneTeam);
    EXPECT_EQ(config.team, 190);
    EXPECT_EQ(config.ssid, "GF-190");
    EXPECT_EQ(config.setupAddress, "192.168.1.1");
    EXPECT_EQ(config.port, 443);
    EXPECT_EQ(config.user, "root");
    EXPECT_EQ(config.certificateSha256, "");
    EXPECT_EQ(config.routerAddress(), "10.1.90.254");
    EXPECT_EQ(config.hubHost, 250);
    EXPECT_EQ(config.hubMac, "");
    EXPECT_EQ(config.dhcpFirst, 20);
    EXPECT_EQ(config.dhcpLast, 199);
    EXPECT_EQ(config.radios, (std::vector<std::string>{"radio0", "radio1"}));
    EXPECT_EQ(config.country, "US");
    EXPECT_FALSE(config.allowWpa2);
    EXPECT_EQ(config.teamPorts, (std::vector<std::string>{"lan1", "lan2", "lan3", "lan4"}));
    EXPECT_EQ(config.uplinkPort, "wan");
    EXPECT_TRUE(config.uplink);
    EXPECT_EQ(config.confirmTimeoutS, 30);
    EXPECT_EQ(config.pollIntervalS, 5);
    EXPECT_EQ(config.routerPasswordRef, "router");
    EXPECT_EQ(config.wifiPasswordRef, "wifi");
  }
}

TEST(FieldRadioConfig, TeamNumbersBecomeSubnets) {
  const auto address = [](int team) {
    Config config;
    config.team = team;
    return config.address(2);
  };
  EXPECT_EQ(address(1), "10.0.1.2");
  EXPECT_EQ(address(190), "10.1.90.2");
  EXPECT_EQ(address(6328), "10.63.28.2");
  EXPECT_EQ(address(10190), "10.101.90.2");
  EXPECT_EQ(address(25599), "10.255.99.2");
}

TEST(FieldRadioConfig, TakesTheTeamAndSsidFromTheFieldConfig) {
  const json field = json::parse(R"({"teams": [
      {"number": 190, "network": {"ssid": "Gompei"}}, {"number": 6328}]})");
  EXPECT_NE(problemWith("{}", field).find("2 teams"), std::string::npos);
  EXPECT_NE(problemWith("{}", json::parse("{}")).find("0 teams"), std::string::npos);
  EXPECT_EQ(parseConfig(json::parse(R"({"team": 190})"), field).ssid, "Gompei");
  EXPECT_EQ(parseConfig(json::parse(R"({"team": 6328})"), field).ssid, "GF-6328");
  // A team the field config doesn't have works too.
  EXPECT_EQ(parseConfig(json::parse(R"({"team": 1})"), field).ssid, "GF-1");
}

TEST(FieldRadioConfig, RefusesAddressesFrcUsesAndClashes) {
  const auto with = [](const std::string& addresses) {
    return problemWith(R"({"addresses": {)" + addresses + "}}");
  };
  EXPECT_EQ(with(R"("router_host": 253)"), "");
  EXPECT_NE(with(R"("router_host": 4)").find("router_host (4) is an address FRC uses"),
            std::string::npos);
  EXPECT_NE(with(R"("hub_host": 205)").find("hub_host (205)"), std::string::npos);
  EXPECT_NE(with(R"("dhcp_first": 10)").find("dhcp_first (10)"), std::string::npos);
  EXPECT_NE(with(R"("dhcp_last": 210)").find("dhcp_last (210)"), std::string::npos);
  EXPECT_NE(with(R"("dhcp_first": 100, "dhcp_last": 50)").find("stay within"), std::string::npos);
  EXPECT_NE(with(R"("dhcp_last": 230)").find("stay within"), std::string::npos);
  EXPECT_EQ(with(R"("dhcp_first": 220, "dhcp_last": 240)"), "");
  EXPECT_EQ(with(R"("dhcp_first": 50, "router_host": 30)"), "");  // below the pool
  EXPECT_NE(with(R"("router_host": 100)").find("inside the DHCP pool"), std::string::npos);
  EXPECT_NE(with(R"("hub_host": 20)").find("inside the DHCP pool"), std::string::npos);
  EXPECT_NE(with(R"("hub_host": 254)").find("the same"), std::string::npos);
}

TEST(FieldRadioConfig, RefusesAnUplinkOnTheRobotNetwork) {
  EXPECT_NE(problemWith(R"({"ports": {"team": ["lan1", "wan"]}})").find("port wan is both"),
            std::string::npos);
  EXPECT_FALSE(parseConfig(json::parse(R"({"uplink": "none"})"), kOneTeam).uplink);
}

TEST(FieldRadioSecrets, ReadsOnlyPrivateFiles) {
  const TempDir dir;
  const auto file = dir.path() / "secrets.json";
  const auto problem = [&](const std::string& name) -> std::string {
    try {
      readSecret(file, name);
    } catch (const SetupError& e) {
      return e.what();
    }
    return {};
  };
  EXPECT_NE(problem("wifi").find("no passwords: create"), std::string::npos);

  const auto write = [&](const std::string& text) {
    ASSERT_TRUE(util::writeFileAtomic(file, text, nullptr, util::FileAccess::kOwnerOnly));
  };
  write(R"({"wifi": "go-gompei", "router": 5})");
  EXPECT_EQ(readSecret(file, "wifi"), "go-gompei");
  EXPECT_NE(problem("router").find("no password called \"router\""), std::string::npos);
  EXPECT_NE(problem("other").find("no password called \"other\""), std::string::npos);
  write("[]");
  EXPECT_NE(problem("wifi").find("no password called"), std::string::npos);
  write(R"({"wifi": "go-gompei)");
  EXPECT_NE(problem("wifi").find("isn't valid JSON"), std::string::npos);
  EXPECT_EQ(problem("wifi").find("go-gompei"), std::string::npos);

#ifndef _WIN32
  write(R"({"wifi": "go-gompei"})");
  std::filesystem::permissions(file, std::filesystem::perms::group_read,
                               std::filesystem::perm_options::add);
  EXPECT_NE(problem("wifi").find("other users can read"), std::string::npos);
#endif
}

}  // namespace
}  // namespace gompeifield::fieldradio
