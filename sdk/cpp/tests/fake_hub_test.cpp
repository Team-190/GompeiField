// FakeHub on its own, with a hand-written client in place of a Tool: it has to
// notice everything the real hub would refuse.

#include "gompeifield/sdk/testing/fake_hub.hpp"

#include <gtest/gtest.h>
#include <httplib.h>

#include <filesystem>
#include <memory>
#include <string>
#include <thread>

#include "gompeifield/sdk/manifest.hpp"
#include "gompeifield/util/crypto.hpp"
#include "gompeifield/util/files.hpp"

namespace gompeifield::sdk::testing {
namespace {

namespace fs = std::filesystem;

const fs::path kManifest = fs::path(GF_SDK_FIXTURES) / "sdk-test" / "gompeifield-tool.toml";

class FakeHubTest : public ::testing::Test {
 protected:
  FakeHub hub_{{.manifest = kManifest}};
  std::unique_ptr<httplib::ws::WebSocketClient> client_ = connect();

  std::unique_ptr<httplib::ws::WebSocketClient> connect() {
    const auto env = hub_.environment();
    auto client = std::make_unique<httplib::ws::WebSocketClient>(
        env.webSocketUrl(), httplib::Headers{{"Authorization", "Bearer " + env.token}});
    EXPECT_TRUE(client->connect());
    return client;
  }
  json registration() {
    json message(jsoncons::json_object_arg);
    message["type"] = "register";
    message["tool_id"] = "sdk-test";
    message["manifest_sha256"] = ManifestInfo::load(kManifest).sha256;
    message["sdk_version"] = "1";
    message["pid"] = 1;
    return message;
  }
  void send(const json& message) { ASSERT_TRUE(client_->send(message.to_string())); }
  void send(const char* text) { ASSERT_TRUE(client_->send(std::string(text))); }

  ::testing::AssertionResult reports(const std::string& problem) {
    const auto found = [&] {
      for (const auto& seen : hub_.problems()) {
        if (seen.find(problem) != std::string::npos) {
          return true;
        }
      }
      return false;
    };
    if (waitUntil(found)) {
      return ::testing::AssertionSuccess();
    }
    return ::testing::AssertionFailure() << "never reported: " << problem;
  }
};

TEST(WaitUntil, GivesUp) {
  EXPECT_FALSE(waitUntil([] { return false; }, 1ms));
}

TEST_F(FakeHubTest, ReportsMessagesThatArentJsonObjects) {
  send(registration());
  ASSERT_TRUE(hub_.waitForRegistration());
  const std::string bytes = "\x01\x02";
  ASSERT_TRUE(client_->send(bytes.data(), bytes.size()));
  send("not json");
  send("[]");
  EXPECT_TRUE(reports("sent a binary message"));
  EXPECT_TRUE(reports("isn't JSON"));
  EXPECT_TRUE(reports("isn't an object"));
  EXPECT_TRUE(hub_.connected());  // none of them ends the connection
}

TEST_F(FakeHubTest, ReportsASecondRegistration) {
  send(registration());
  send(registration());
  EXPECT_TRUE(reports("registered twice"));
}

TEST_F(FakeHubTest, ReportsAnUnsupportedSdkVersion) {
  auto message = registration();
  message["sdk_version"] = "99";
  send(message);
  EXPECT_TRUE(reports("unsupported sdk_version"));
}

TEST_F(FakeHubTest, ReportsMissingFieldsAndClosesOnTheWrongTool) {
  send(R"({"type": "register"})");
  EXPECT_TRUE(reports("register without a string tool_id"));
  EXPECT_TRUE(reports("register without a string manifest_sha256"));
  EXPECT_TRUE(reports("register without a string sdk_version"));
  EXPECT_TRUE(reports("register without an integer pid"));
  EXPECT_TRUE(reports("register with tool_id ''"));
  EXPECT_TRUE(hub_.waitForDisconnect());
}

TEST_F(FakeHubTest, ReportsFieldsOfTheWrongType) {
  send(R"({"type": "register", "tool_id": 5, "manifest_sha256": 5, "sdk_version": 1, "pid": "x"})");
  EXPECT_TRUE(reports("register without a string tool_id"));
  EXPECT_TRUE(reports("register without an integer pid"));
}

TEST_F(FakeHubTest, ReportsBadLogs) {
  send(registration());
  send(R"({"type": "log", "level": "info", "message": 5})");
  EXPECT_TRUE(reports("log without a string message"));
}

TEST_F(FakeHubTest, TakesAFieldBeforeAndAfterTheToolIsThere) {
  hub_.setField(json::parse(R"({"version": 2})"));
  send(registration());
  ASSERT_TRUE(hub_.waitForRegistration());
  std::string text;
  while (text.find("configure") == std::string::npos) {
    ASSERT_EQ(client_->read(text), httplib::ws::ReadResult::Text);
  }
  EXPECT_EQ(json::parse(text)["field"]["version"].as<int>(), 2);
  client_->close();
  ASSERT_TRUE(hub_.waitForDisconnect());
  hub_.setField(json::parse(R"({"version": 3})"));  // nobody to send it to
  EXPECT_FALSE(hub_.callAction("echo").has_value());
}

TEST_F(FakeHubTest, ClosesOnTheWrongManifest) {
  auto message = registration();
  message["manifest_sha256"] = "0000";
  send(message);
  EXPECT_TRUE(reports("manifest_sha256 that doesn't match"));
  EXPECT_TRUE(hub_.waitForDisconnect());
}

TEST_F(FakeHubTest, ClosesWhenSomethingComesBeforeRegister) {
  send(R"({"type": "heartbeat", "status": "ok"})");
  EXPECT_TRUE(reports("sent 'heartbeat' before register"));
  EXPECT_TRUE(hub_.waitForDisconnect());
}

TEST_F(FakeHubTest, RefusesASecondConnection) {
  ASSERT_TRUE(waitUntil([&] { return hub_.connected(); }));
  const auto second = connect();
  EXPECT_TRUE(reports("a second control channel"));
  EXPECT_TRUE(hub_.connected());
}

TEST_F(FakeHubTest, ReportsBadActionResults) {
  send(registration());
  ASSERT_TRUE(hub_.waitForRegistration());
  // callAction() waits, so the answer comes from another thread.
  const auto answer = [&](const std::string& call, const std::string& result) {
    std::string text;
    while (client_->read(text) == httplib::ws::ReadResult::Text) {
      if (text.find("action.call") != std::string::npos) {
        client_->send(R"({"type": "action.result", "call_id": ")" + call + R"(", "result": )" +
                      result + "}");
        return;
      }
    }
  };
  std::thread first([&] { answer("call-1", R"({"message": "no ok"})"); });
  auto reply = hub_.callAction("echo");
  first.join();
  ASSERT_TRUE(reply.has_value());
  EXPECT_FALSE(reply->ok);
  EXPECT_TRUE(reports("action.result without result.ok"));

  int call = 2;
  for (const char* result : {"5", R"({"ok": "yes"})", R"({"ok": true})"}) {
    std::thread next([&] { answer("call-" + std::to_string(call), result); });
    reply = hub_.callAction("echo");
    next.join();
    ++call;
    ASSERT_TRUE(reply.has_value()) << result;
    EXPECT_EQ(reply->ok, result == std::string(R"({"ok": true})"));
    EXPECT_TRUE(reply->data.is_object() || !reply->ok);
  }

  std::thread second([&] { answer("call-5", R"({"ok": true, "data": 5})"); });
  reply = hub_.callAction("echo");
  second.join();
  ASSERT_TRUE(reply.has_value());
  EXPECT_TRUE(reply->ok);
  EXPECT_TRUE(reports("data that isn't an object"));
}

TEST_F(FakeHubTest, HasNoAnswerWithoutATool) { EXPECT_FALSE(hub_.callAction("echo").has_value()); }

TEST(FakeHubOptions, ConfigVersionAndDataDirAreYours) {
  const auto dir = fs::temp_directory_path() / ("gf-fake-hub-test-" + util::randomToken(6));
  fs::create_directories(dir);
  ASSERT_TRUE(util::writeFileAtomic(dir / "tool.toml", "[tool]\nid = \"bare\"\n"));
  {
    FakeHub given({.manifest = dir / "tool.toml",
                   .config = json::parse(R"({"rate": 1})"),
                   .dataDir = dir / "data"});
    EXPECT_EQ(given.environment().dataDir, dir / "data");
    EXPECT_EQ(given.manifestPath(), dir / "tool.toml");
    EXPECT_EQ(given.configVersion(), 1);
    given.setConfig(json::parse(R"({"rate": 2})"));
    EXPECT_EQ(given.configVersion(), 2);
    FakeHub none({.manifest = dir / "tool.toml"});  // no config.default.json: {}
    EXPECT_FALSE(none.connected());
  }
  EXPECT_TRUE(fs::exists(dir / "data"));  // yours, so it's kept
  fs::remove_all(dir);
}

}  // namespace
}  // namespace gompeifield::sdk::testing
