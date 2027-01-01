#include "gompeifield/fieldradio/router.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <functional>

#include "mock_router.hpp"
#include "temp_dir.hpp"

namespace gompeifield::fieldradio {
namespace {

using namespace std::chrono_literals;
using Kind = RouterError::Kind;

class RouterTest : public ::testing::Test {
 protected:
  gompeifield::testing::TempDir dir_;
  testing::MockRouter mock_{dir_.path()};

  Endpoint endpoint() {
    return {testing::kSetupAddress, mock_.port(), mock_.fingerprint(), 2000ms};
  }
  std::unique_ptr<Router> login() {
    return std::make_unique<Router>(endpoint(), "root", "router-password");
  }
  static std::pair<Kind, std::string> errorOf(const std::function<void()>& work) {
    try {
      work();
    } catch (const RouterError& e) {
      return {e.kind(), e.what()};
    }
    ADD_FAILURE() << "no RouterError";
    return {Kind::kFailed, ""};
  }
};

TEST_F(RouterTest, LogsInOverThePinnedCertificate) {
  EXPECT_EQ(login()->version(), "OpenWrt mock");
  auto lower = endpoint();
  std::ranges::transform(lower.certificateSha256, lower.certificateSha256.begin(),
                         [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  EXPECT_NO_THROW(Router(lower, "root", "router-password"));
}

TEST_F(RouterTest, SendsNothingToAnUntrustedRouter) {
  auto unpinned = endpoint();
  unpinned.certificateSha256.clear();
  const auto first = errorOf([&] { Router(unpinned, "root", "router-password"); });
  EXPECT_EQ(first.first, Kind::kUntrusted);
  EXPECT_NE(first.second.find("set router.certificate_sha256 to " + mock_.fingerprint()),
            std::string::npos);

  auto other = endpoint();
  other.certificateSha256[0] = other.certificateSha256[0] == 'A' ? 'B' : 'A';
  const auto changed = errorOf([&] { Router(other, "root", "router-password"); });
  EXPECT_EQ(changed.first, Kind::kUntrusted);
  EXPECT_NE(changed.second.find("isn't the trusted one"), std::string::npos);
  EXPECT_EQ(mock_.calls("session login"), 0);
}

TEST_F(RouterTest, TellsWhatWentWrong) {
  EXPECT_EQ(errorOf([&] { Router(endpoint(), "root", "wrong"); }).first, Kind::kDenied);

  auto router = login();
  EXPECT_EQ(errorOf([&] { Router(endpoint(), "old-session").version(); }).first, Kind::kDenied);

  mock_.answerWith("system board", R"({"error": {"code": -32000, "message": "Object not found"}})");
  EXPECT_EQ(errorOf([&] { router->version(); }),
            std::make_pair(Kind::kFailed, std::string("system board: Object not found")));
  mock_.answerWith("system board", R"({"result": [4]})");
  EXPECT_EQ(errorOf([&] { router->version(); }).second, "system board: not found");
  mock_.answerWith("system board", R"({"result": [5]})");
  EXPECT_EQ(errorOf([&] { router->version(); }).second, "system board: not found");
  mock_.answerWith("system board", R"({"result": [6]})");
  EXPECT_EQ(errorOf([&] { router->version(); }).first, Kind::kDenied);
  mock_.answerWith("system board", R"({"result": [7]})");
  EXPECT_EQ(errorOf([&] { router->version(); }).second, "system board: ubus error 7");
  mock_.answerWith("system board", "<html>");
  EXPECT_EQ(errorOf([&] { router->version(); }).first, Kind::kUnreachable);

  mock_.stop();
  EXPECT_EQ(errorOf([&] { router->version(); }).first, Kind::kUnreachable);
}

TEST_F(RouterTest, AppliesEveryKindOfChangeAndConfirms) {
  mock_.setState({{"network",
                   {{"lan", {"interface", {{"proto", "static"}, {"mtu", "1400"}}}},
                    {"old", {"interface", {}}}}},
                  {"firewall", {}}});
  auto router = login();
  const UciState wanted{{"network",
                         {{"lan", {"interface", {{"proto", "dhcp"}}}},
                          {"new", {"device", {{"ports", std::vector<std::string>{"a", "b"}}}}}}},
                        {"firewall", {{"any", {"rule", {{"name", "ping"}}, true}}}}};
  router->apply(diff(router->readState(), wanted), 30s);
  EXPECT_FALSE(mock_.confirmed());
  router->confirm();
  EXPECT_TRUE(mock_.confirmed());
  EXPECT_TRUE(diff(router->readState(), wanted).empty());
}

TEST_F(RouterTest, AFailedChangeLeavesNothingStaged) {
  const UciState before{{"network", {{"lan", {"interface", {{"proto", "static"}}}}}}};
  mock_.setState(before);
  auto router = login();
  const std::vector<Change> changes{
      {Change::Kind::kSet, "network", "lan", "", {{"proto", "dhcp"}}},
      {Change::Kind::kRemoveSection, "network", "nosuch", "interface", {}}};
  EXPECT_EQ(errorOf([&] { router->apply(changes, 30s); }).first, Kind::kFailed);
  EXPECT_EQ(mock_.calls("uci revert"), 1);
  EXPECT_EQ(mock_.calls("uci apply"), 0);
  // The next apply doesn't bring the first change along.
  router->apply({{Change::Kind::kSet, "network", "lan", "", {{"mtu", "1400"}}}}, 30s);
  EXPECT_EQ(mock_.state()["network"]["lan"].options.at("proto"), Value("static"));

  // Nor does it hang on a router that's gone.
  mock_.answerWith("uci set", "gone");
  mock_.answerWith("uci revert", "gone");
  EXPECT_EQ(errorOf([&] { router->apply(changes, 30s); }).first, Kind::kUnreachable);
}

TEST_F(RouterTest, ReadsTheUplinkLeasesAndPings) {
  auto router = login();
  EXPECT_FALSE(router->uplink().up);  // no such interface

  mock_.setState({{"network", {{"gf_uplink", {"interface", {}}}}}});
  auto uplink = router->uplink();
  EXPECT_TRUE(uplink.up);
  EXPECT_EQ(uplink.address, "203.0.113.7");
  EXPECT_EQ(uplink.receivedBytes, 1000);
  EXPECT_EQ(uplink.sentBytes, 500);
  mock_.with([](auto& m) { m.uplinkHasAddress = false; });
  EXPECT_EQ(router->uplink().address, "");
  mock_.with([](auto& m) { m.uplinkUp = false; });
  EXPECT_FALSE(router->uplink().up);

  mock_.with([](auto& m) {
    m.leases = 3;
    m.reachable["10.1.90.2"] = true;
  });
  EXPECT_EQ(router->leaseCount(), 3);
  EXPECT_TRUE(router->ping("10.1.90.2"));
  EXPECT_FALSE(router->ping("10.1.90.1"));
}

}  // namespace
}  // namespace gompeifield::fieldradio
