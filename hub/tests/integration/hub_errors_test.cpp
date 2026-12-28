// A real gompeifieldd when things go wrong: tools that break the protocol,
// requests it has to refuse, files it can't read or write, and ports it
// can't have.

#ifndef _WIN32
#include <sys/resource.h>
#endif

#include <future>

#include "hub_harness.hpp"

#ifdef GOMPEIFIELD_HAS_TLS
#include "gompeifield/tls/certificate.hpp"
#endif

#ifndef _WIN32
#include <sys/un.h>

#include <cstddef>
#endif

namespace gompeifield::testing {
namespace {

namespace fs = std::filesystem;

class HubErrors : public HubFixture {
 protected:
  void write(const fs::path& file, const std::string& contents) {
    ASSERT_TRUE(util::writeFileAtomic(file, contents));
  }
  // Puts a folder where a file should go, so the hub can't write it.
  void block(const fs::path& file) {
    fs::remove_all(file);
    fs::create_directories(file / "in-the-way");
  }
  std::string detailOf(const Reply& reply) {
    return reply.body.is_object() ? reply.body.get_value_or<std::string>("detail", "") : "";
  }
  ::testing::AssertionResult saysInHubLog(const std::string& text) {
    if (waitUntil([&] { return hubLogContains(text); })) {
      return ::testing::AssertionSuccess();
    }
    return ::testing::AssertionFailure() << "the hub never logged: " << text;
  }
};

TEST_F(HubErrors, IgnoresMessagesItDoesntUnderstand) {
  installTool({.id = "odd", .mode = "odd-messages"});
  setPassword();
  startHub();
  login();
  ASSERT_TRUE(waitUntil([&] { return logsContain("odd", "sent every odd message"); }));
  EXPECT_TRUE(waitUntil([&] { return logsContain("odd", "ignored a binary message"); }));
  EXPECT_TRUE(waitUntil([&] { return logsContain("odd", "ignored a message that isn't JSON"); }));
  EXPECT_TRUE(
      waitUntil([&] { return logsContain("odd", "ignored a message that isn't a JSON object"); }));
  // Its own bad news counts; the good heartbeats after it bring it back.
  EXPECT_TRUE(waitUntil([&] { return logsContain("odd", "without a string 'message'"); }));
  EXPECT_TRUE(waitUntil([&] { return logsContain("odd", "at level five"); }));
  ASSERT_TRUE(waitForState("odd", "running"));
  const auto streams = get("/api/v1/tools/odd").body["streams"];
  ASSERT_EQ(streams.size(), 1U);
  EXPECT_EQ(streams[0].as<std::string>(), "camera");

  // Told to stop, it registers again instead: refused.
  EXPECT_EQ(request("POST", "/api/v1/tools/odd/stop").status, 202);
  ASSERT_TRUE(waitForState("odd", "stopped"));
  EXPECT_TRUE(waitUntil([&] { return logsContain("odd", "control channel closed"); }));
}

TEST_F(HubErrors, RefusesBadRegistrations) {
  for (const char* mode : {"bad-id", "bad-sdk", "heartbeat-first"}) {
    installTool({.id = mode, .mode = mode, .startupTimeout = "1s", .restart = "never"});
  }
  startHub();
  EXPECT_TRUE(waitForState("bad-id", "crashed"));
  EXPECT_TRUE(waitForState("bad-sdk", "crashed"));
  EXPECT_TRUE(waitForState("heartbeat-first", "crashed"));
  EXPECT_TRUE(logsContain("bad-id", "doesn't match this launch's token"));
  EXPECT_TRUE(logsContain("bad-sdk", "sdk_version '99' isn't supported"));
  EXPECT_TRUE(logsContain("heartbeat-first", "send register first"));
}

TEST_F(HubErrors, ANewConnectionReplacesTheOldOne) {
  installTool({.id = "twice", .mode = "reconnect"});
  startHub();
  ASSERT_TRUE(waitUntil([&] { return logsContain("twice", "the first channel was closed"); }));
  EXPECT_TRUE(waitForState("twice", "running"));
}

TEST_F(HubErrors, AToolCanComeBackAfterLosingItsConnection) {
  installTool({.id = "back", .mode = "drop-and-return"});
  setPassword();
  startHub();
  login();
  ASSERT_TRUE(waitUntil([&] { return logsContain("back", "control channel closed"); }));
  EXPECT_TRUE(waitUntil([&] {
    return request("POST", "/api/v1/tools/back/actions/echo", R"({"n": 1})").status == 200;
  }));
  EXPECT_TRUE(waitForState("back", "running"));
}

TEST_F(HubErrors, StopsAToolThatLostItsConnection) {
  installTool({.id = "lost", .mode = "drop", .shutdownTimeout = "500ms"});
  setPassword();
  startHub();
  login();
  ASSERT_TRUE(waitUntil([&] { return logsContain("lost", "control channel closed"); }));
  EXPECT_EQ(request("POST", "/api/v1/tools/lost/stop").status, 202);
  EXPECT_TRUE(waitForState("lost", "stopped"));  // nobody to ask, so it's killed
}

TEST_F(HubErrors, ADegradedToolStillCounts) {
  installTool({.id = "unwell", .mode = "unwell"});
  installTool({.id = "needy", .dependsOn = {"unwell"}});
  setPassword();
  startHub({"--probation-ms", "100"});
  login();
  ASSERT_TRUE(waitForState("unwell", "degraded"));
  EXPECT_TRUE(waitForState("needy", "running"));
  EXPECT_EQ(request("POST", "/api/v1/tools/unwell/actions/echo", R"({"n": 1})").status, 200);
  const auto malformed = request("POST", "/api/v1/tools/unwell/actions/fail");
  EXPECT_EQ(malformed.status, 502);
  EXPECT_NE(detailOf(malformed).find("malformed action result"), std::string::npos);
  // An upgrade that ends up degraded is kept.
  ASSERT_EQ(upload(bundleOf({.id = "unwell", .version = "2.0.0", .mode = "unwell"})).status, 202);
  EXPECT_TRUE(waitUntil([&] { return logsContain("unwell", "upgrade to 2.0.0 kept"); }));
}

TEST_F(HubErrors, RefusesBadRequests) {
  installTool({.id = "alpha"});
  setPassword();
  startHub();
  login();
  EXPECT_EQ(request("POST", "/api/v1/session", R"({"password": 5})").status, 400);
  EXPECT_EQ(request("PUT", "/api/v1/tools/alpha/config", "").status, 400);
  EXPECT_EQ(request("POST", "/api/v1/session", "{}").status, 400);
  EXPECT_EQ(request("PUT", "/api/v1/field", "{not json").status, 400);
  EXPECT_EQ(request("POST", "/api/v1/tools/alpha/actions/echo", "{not json").status, 400);
  for (const char* limit : {"0", "10001", "many", "5x", "%225"}) {  // %22 is "
    EXPECT_EQ(get(std::string("/api/v1/tools/alpha/logs?limit=") + limit).status, 400) << limit;
  }
  EXPECT_EQ(get("/api/v1/tools/alpha/logs?limit=%225%22").status, 200);
  EXPECT_EQ(upload("not a zip", "application/zip").status, 422);
  const auto noRoute = get("/api/v1/nope");
  EXPECT_EQ(noRoute.status, 404);
  EXPECT_EQ(noRoute.body["status"].as<int>(), 404);

  const httplib::Headers headers{{"Cookie", cookie()}};
  const auto text = client().Put("/api/v1/tools/alpha/config", headers, "{}", "text/plain");
  ASSERT_TRUE(static_cast<bool>(text));
  EXPECT_EQ(text->status, 415);
  // A body of unknown length ("chunked").
  const auto chunked = client().Put(
      "/api/v1/tools/alpha/config", headers,
      [](std::size_t, httplib::DataSink& sink) {
        sink.write("{}", 2);
        sink.done();
        return true;
      },
      "application/json");
  EXPECT_TRUE(!chunked || chunked->status == 411) << chunked->status;
}

TEST_F(HubErrors, AnActionEndsWhenItsToolGoesAway) {
  installTool({.id = "alpha"});
  installTool({.id = "beta"});
  setPassword();
  startHub({"--action-timeout-ms", "3000"});
  login();
  ASSERT_TRUE(waitForState("alpha", "running"));
  ASSERT_TRUE(waitForState("beta", "running"));
  const auto slow = [&](const std::string& id) {
    return std::async(std::launch::async, [this, id] {
      httplib::Client own(baseUrl());
      secure(own);
      own.set_read_timeout(10, 0);
      const auto result = own.Post("/api/v1/tools/" + id + "/actions/slow",
                                   httplib::Headers{{"Cookie", cookie()}}, "", "");
      return result ? result->status : 0;
    });
  };
  auto alpha = slow("alpha");
  auto beta = slow("beta");
  ASSERT_TRUE(waitUntil([&] {
    return logsContain("alpha", "slow action called") && logsContain("beta", "slow action called");
  }));
  EXPECT_EQ(request("POST", "/api/v1/tools/alpha/restart").status, 202);
  EXPECT_EQ(alpha.get(), 409);  // at once
  EXPECT_EQ(beta.get(), 504);   // not beta's problem: it runs into the timeout
}

TEST_F(HubErrors, RefusesChangesWhileShuttingDown) {
  installTool({.id = "stubborn", .mode = "ignore-shutdown", .shutdownTimeout = "4s"});
  setPassword();
  startHub();
  login();
  ASSERT_TRUE(waitForState("stubborn", "running"));
  const auto bundle = bundleOf({.id = "demo"});
  httplib::ws::WebSocketClient dashboard(wsUrl());
  secure(dashboard);
  ASSERT_TRUE(static_cast<bool>(dashboard.connect()));  // open until the hub closes it
  requestStop();
  ASSERT_TRUE(waitForState("stubborn", "stopping"));
  const auto restart = request("POST", "/api/v1/tools/stubborn/restart");
  EXPECT_EQ(restart.status, 409);
  EXPECT_NE(detailOf(restart).find("shutting down"), std::string::npos) << detailOf(restart);
  const auto install = upload(bundle);
  EXPECT_EQ(install.status, 409);
  EXPECT_NE(detailOf(install).find("shutting down"), std::string::npos) << detailOf(install);
  EXPECT_EQ(stopHub(), 0);
}

TEST_F(HubErrors, SaysWhenItCantSave) {
  installTool({.id = "alpha"});
  setPassword();
  startHub();
  login();
  ASSERT_TRUE(waitForState("alpha", "running"));
  const auto toolData = dataDir() / "tools" / "alpha";
  block(toolData / "config.json");
  EXPECT_EQ(request("PUT", "/api/v1/tools/alpha/config", R"({"exit_config_error": false})").status,
            500);
  EXPECT_EQ(get("/api/v1/tools/alpha/config").body["version"].as<int>(), 1);

  auto field = get("/api/v1/field").body;
  field["version"] = 2;
  block(dataDir() / "field.json");
  EXPECT_EQ(request("PUT", "/api/v1/field", field.to_string()).status, 500);
  EXPECT_EQ(get("/api/v1/field").body["version"].as<int>(), 1);

  block(toolData / "state.json");
  EXPECT_EQ(request("POST", "/api/v1/tools/alpha/disable").status, 202);
  EXPECT_TRUE(saysInHubLog("alpha: can't save disabled state"));
  EXPECT_TRUE(waitForState("alpha", "disabled"));  // for this run, all the same
}

TEST_F(HubErrors, StartsAnywayWithDamagedFiles) {
  installTool({.id = "alpha"});
  write(dataDir() / "field.json", "{not json");
  write(dataDir() / "tools" / "alpha" / "state.json", "{not json");
  fs::create_directories(dataDir() / "bundles" / "leftover");
  startHub();
  EXPECT_TRUE(waitForState("alpha", "running"));
  EXPECT_TRUE(hubLogContains("using the default field config"));
  EXPECT_TRUE(hubLogContains("alpha: ignoring unreadable state.json"));
  EXPECT_TRUE(hubLogContains("leftover: no readable state.json"));
}

TEST_F(HubErrors, StartsNothingWhenADependencyIsMissing) {
  installTool({.id = "alpha"});
  installTool({.id = "needy", .dependsOn = {"ghost"}});
  startHub();
  EXPECT_TRUE(saysInHubLog("tools not started automatically: \"needy\" depends on \"ghost\""));
  EXPECT_EQ(toolState("alpha"), "stopped");
  EXPECT_EQ(toolState("needy"), "stopped");
  EXPECT_EQ(stopHub(), 0);
}

TEST_F(HubErrors, AToolWithoutItsProgramCrashes) {
  installTool({.id = "empty", .restart = "never"});
  fs::remove_all(toolsDir() / "empty" / "bin");
  startHub();
  ASSERT_TRUE(waitForState("empty", "crashed"));
  EXPECT_TRUE(logsContain("empty", "can't start: "));
}

TEST_F(HubErrors, StartsNoToolsWithNoAutostart) {
  installTool({.id = "alpha"});
  startHub({"--no-autostart", "--bundles-dir", (root() / "elsewhere").string()});
  std::this_thread::sleep_for(500ms);
  EXPECT_EQ(toolState("alpha"), "stopped");
}

TEST_F(HubErrors, WontStartOnAddressesItCantHave) {
  EXPECT_EQ(runHubToExit({"--bind", "203.0.113.1"}), 1);  // TEST-NET-3: never this machine's
  EXPECT_TRUE(hubLogContains("can't listen on 203.0.113.1"));

  // Something else is already on the NT4 port.
  const auto other = ::socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  const int port = freePort();
  addr.sin_port = htons(static_cast<std::uint16_t>(port));
  ASSERT_EQ(::bind(other, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)), 0);
  ASSERT_EQ(::listen(other, 1), 0);
  const auto taken = std::to_string(port);
  EXPECT_EQ(runHubToExit({"--nt-port", taken}), 1);
  EXPECT_TRUE(hubLogContains("NT4 port " + taken + " is already in use"));
  EXPECT_EQ(runHubToExit({"--http-port", taken}), 1);
  EXPECT_TRUE(hubLogContains("can't listen on 127.0.0.1:" + taken));
  httplib::detail::close_socket(other);
}

TEST_F(HubErrors, ReadsPortNumbersStrictly) {
  for (const char* port : {"80x", "-1", "70000", "http"}) {
    EXPECT_EQ(runHubToExit({"--http-port", port}), 2) << port;
  }
}

TEST_F(HubErrors, ListensOnEveryAddress) {
  installTool({.id = "alpha"});
  startHub({"--bind", "0.0.0.0"});
  EXPECT_TRUE(waitForState("alpha", "running"));  // it connected over loopback
  EXPECT_EQ(stopHub(), 0);
  startHub({"--bind", ""});  // the same as 0.0.0.0
  EXPECT_TRUE(waitForState("alpha", "running"));
  EXPECT_EQ(stopHub(), 0);
  // Whether this is IPv4 or IPv6 is up to the machine, so only the start is checked.
  startHub({"--bind", "localhost"});
  EXPECT_TRUE(hubLogContains("control API on localhost:"));
}

#ifndef _WIN32
TEST_F(HubErrors, RestsWhileToolsShutDown) {
  installTool({.id = "stubborn", .mode = "wont-stop", .shutdownTimeout = "3s"});
  startHub();
  ASSERT_TRUE(waitForState("stubborn", "running"));
  const auto asked = std::chrono::steady_clock::now();
  EXPECT_EQ(stopHub(), 0);
  // The hub waits 3 s for the tool, then kills it.
  ASSERT_GE(std::chrono::steady_clock::now() - asked, 3s);
  rusage used{};
  ASSERT_EQ(::getrusage(RUSAGE_CHILDREN, &used), 0);
  // Everything the hub and its tool ever did, starting up included.
  const auto ms = [](const timeval& t) { return t.tv_sec * 1000 + t.tv_usec / 1000; };
  EXPECT_LT(ms(used.ru_utime) + ms(used.ru_stime), 1500);
}
#endif

TEST_F(HubErrors, RefusesOtherKindsOfAuthorization) {
  startHub();
  httplib::ws::WebSocketClient ws(wsUrl(), {{"Authorization", "Basic dXNlcjpwYXNz"}});
  secure(ws);
  const auto result = ws.connect();
  EXPECT_FALSE(static_cast<bool>(result));
  EXPECT_EQ(result.status(), 401);
}

TEST_F(HubErrors, LooksInEveryToolsDir) {
  installTool({.id = "alpha"});
  writeTool(root() / "more" / "beta", {.id = "beta"});
  startHub({"--tools-dir", (root() / "more").string()});
  EXPECT_TRUE(waitForState("alpha", "running"));
  EXPECT_TRUE(waitForState("beta", "running"));
  EXPECT_TRUE(hubLogContains(toolsDir().string() + ", " + (root() / "more").string()));
}

#ifdef GOMPEIFIELD_HAS_TLS
TEST_F(HubErrors, TheSessionCookieIsOnlySecureWithTls) {
  setPassword();
  const std::string body = std::string(R"({"password": ")") + kPassword + "\"}";
  for (const bool tls : {true, false}) {
    startHub(tls ? std::vector<std::string>{} : std::vector<std::string>{"--no-tls"});
    const auto reply = request("POST", "/api/v1/session", body);
    ASSERT_EQ(reply.status, 204);
    const auto cookie = reply.headers.find("Set-Cookie");
    ASSERT_NE(cookie, reply.headers.end());
    EXPECT_EQ(cookie->second.find("; Secure") != std::string::npos, tls) << cookie->second;
    EXPECT_EQ(stopHub(), 0);
  }
}
#endif

TEST_F(HubErrors, RefusesChangesToAToolBeingRemoved) {
  setPassword();
  startHub();
  login();
  ASSERT_EQ(upload(bundleOf({.id = "demo", .mode = "ignore-shutdown"})).status, 202);
  ASSERT_TRUE(waitForState("demo", "running"));
  ASSERT_EQ(request("DELETE", "/api/v1/tools/demo").status, 204);
  EXPECT_EQ(request("POST", "/api/v1/tools/demo/start").status, 409);
  EXPECT_EQ(request("DELETE", "/api/v1/tools/demo").status, 409);
  EXPECT_TRUE(waitUntil([&] { return get("/api/v1/tools/demo").status == 404; }));
}

TEST_F(HubErrors, KeepsWorkingWithoutABundlesHistory) {
  setPassword();
  startHub();
  login();
  ASSERT_EQ(upload(bundleOf({.id = "demo"})).status, 202);
  ASSERT_TRUE(waitForState("demo", "running"));
  fs::remove(dataDir() / "bundles" / "demo" / "state.json");
  EXPECT_TRUE(get("/api/v1/tools/demo").body["previous_version"].is_null());
  const auto rollback = request("POST", "/api/v1/tools/demo/rollback");
  EXPECT_EQ(rollback.status, 409);
  EXPECT_NE(detailOf(rollback).find("no previous version"), std::string::npos);
}

TEST_F(HubErrors, ARollbackLeavesAStoppedToolStopped) {
  setPassword();
  installTool({.id = "demo"});
  installTool({.id = "other"});
  startHub({"--probation-ms", "100"});
  login();
  ASSERT_EQ(upload(bundleOf({.id = "demo", .version = "2.0.0"})).status, 202);
  ASSERT_TRUE(waitUntil([&] { return logsContain("demo", "upgrade to 2.0.0 kept"); }));
  ASSERT_EQ(stopHub(), 0);
  startHub();  // demo's bundle is over its tools-dir copy; other only has that
  login();
  EXPECT_TRUE(hubLogContains("demo: the installed bundle (2.0.0) overrides "));
  ASSERT_TRUE(waitForState("demo", "running"));
  ASSERT_EQ(request("POST", "/api/v1/tools/demo/stop").status, 202);
  ASSERT_TRUE(waitForState("demo", "stopped"));
  ASSERT_EQ(request("POST", "/api/v1/tools/demo/rollback").status, 202);
  ASSERT_TRUE(waitUntil(
      [&] { return get("/api/v1/tools/demo").body["version"].as<std::string>() == "1.0.0"; }));
  EXPECT_EQ(toolState("demo"), "stopped");
}

TEST_F(HubErrors, AnUpgradeLooksAtWhatWasSavedAsDisabled) {
  setPassword();
  installTool({.id = "demo"});
  startHub();
  login();
  ASSERT_TRUE(waitForState("demo", "running"));
  write(dataDir() / "tools" / "demo" / "state.json", R"({"disabled": true})");
  ASSERT_EQ(upload(bundleOf({.id = "demo", .version = "2.0.0"})).status, 202);
  ASSERT_TRUE(waitForState("demo", "disabled"));
  EXPECT_EQ(get("/api/v1/tools/demo").body["version"].as<std::string>(), "2.0.0");
}

TEST_F(HubErrors, AnUpgradeThatCantUseItsConfigRollsBack) {
  setPassword();
  installTool({.id = "demo"});
  startHub();
  login();
  ASSERT_TRUE(waitForState("demo", "running"));
  const auto v2 = bundleOf(
      {.id = "demo", .version = "2.0.0", .defaultConfig = R"({"exit_config_error": true})"});
  ASSERT_EQ(upload(v2).status, 202);
  EXPECT_TRUE(waitUntil([&] {
    const auto last = get("/api/v1/tools/demo").body["last_rollback"];
    return last.is_object() &&
           last["reason"].as<std::string>().find("version 2.0.0 config-error") != std::string::npos;
  }));
  EXPECT_TRUE(waitForState("demo", "running"));
}

TEST_F(HubErrors, RunsWithoutAReadyFile) {
  write(root() / "a-file", "x");
  spawnHub({"--ready-file", (root() / "a-file" / "ready.json").string()});
  EXPECT_TRUE(saysInHubLog("can't write ready file"));
  EXPECT_EQ(stopHub(), 0);
}

TEST_F(HubErrors, FinishesARecordingWhenItStops) {
  setPassword();
  startHub();
  login();
  const auto started = request("POST", "/api/v1/recording/start");
  ASSERT_EQ(started.status, 200);
  const auto file = dataDir() / "recordings" / started.body["file"].as<std::string>();
  EXPECT_EQ(stopHub(), 0);
  EXPECT_TRUE(hubLogContains("recording saved to "));
  EXPECT_NE(util::readFile(file).value_or("").find("NT:/GompeiField/hub/"), std::string::npos);
}

TEST_F(HubErrors, KeepsTheEndOfARecording) {
  setPassword();
  startHub();
  login();
  // Stopped at different moments of the 0.25 s between two writes.
  for (const auto length : {0ms, 100ms, 240ms, 260ms}) {
    const auto started = request("POST", "/api/v1/recording/start");
    ASSERT_EQ(started.status, 200);
    std::this_thread::sleep_for(length);
    ASSERT_EQ(request("POST", "/api/v1/recording/stop").status, 200);
    const auto file = dataDir() / "recordings" / started.body["file"].as<std::string>();
    const auto contents = util::readFile(file).value_or("");
    EXPECT_NE(contents.find("NT:/GompeiField/hub/"), std::string::npos) << length.count();
    EXPECT_TRUE(contents.ends_with("recording stopped")) << length.count();
    fs::remove(file);  // names only have seconds
  }
}

TEST_F(HubErrors, RefusesABundleItCantStore) {
  setPassword();
  startHub();
  login();
  write(dataDir() / "bundles" / "demo", "a file where the tool's folder goes");
  const auto reply = upload(bundleOf({.id = "demo"}));
  EXPECT_EQ(reply.status, 500);
  EXPECT_NE(detailOf(reply).find("can't move the bundle"), std::string::npos) << detailOf(reply);
}

TEST_F(HubErrors, AnUpgradeLeavesADisabledToolDisabled) {
  setPassword();
  installTool({.id = "demo"});
  startHub();
  login();
  ASSERT_TRUE(waitForState("demo", "running"));
  ASSERT_EQ(request("POST", "/api/v1/tools/demo/disable").status, 202);
  ASSERT_TRUE(waitForState("demo", "disabled"));
  ASSERT_EQ(upload(bundleOf({.id = "demo", .version = "2.0.0"})).status, 202);
  ASSERT_TRUE(waitUntil(
      [&] { return get("/api/v1/tools/demo").body["version"].as<std::string>() == "2.0.0"; }));
  EXPECT_EQ(toolState("demo"), "disabled");
}

TEST_F(HubErrors, ARollbackLeavesAConfigItCantUseSetAside) {
  setPassword();
  startHub({"--probation-ms", "100"});
  login();
  ASSERT_EQ(upload(bundleOf({.id = "demo"})).status, 202);
  ASSERT_TRUE(waitForState("demo", "running"));
  const auto aside = dataDir() / "tools" / "demo" / "config.json.invalid";
  std::string version = "1.0.0";
  for (const char* contents : {R"({"version": 3, "config": {"unknown": 1}})", "{not json"}) {
    version = version == "1.0.0" ? "2.0.0" : "3.0.0";
    ASSERT_EQ(upload(bundleOf({.id = "demo", .version = version})).status, 202);
    ASSERT_TRUE(waitUntil([&] {
      const auto tool = get("/api/v1/tools/demo").body;
      return tool["version"].as<std::string>() == version &&
             tool["state"].as<std::string>() == "running" && !tool["on_probation"].as<bool>();
    }));
    write(aside, contents);
    ASSERT_EQ(request("POST", "/api/v1/tools/demo/rollback").status, 202);
    ASSERT_TRUE(waitUntil([&] {
      const auto tool = get("/api/v1/tools/demo").body;
      return tool["version"].as<std::string>() != version &&
             tool["state"].as<std::string>() == "running";
    }));
    EXPECT_EQ(util::readFile(aside), contents);
    EXPECT_EQ(get("/api/v1/tools/demo/config").body["version"].as<int>(), 1);
  }
}

#ifndef _WIN32  // where a running program can't be deleted, or the shell isn't sh

TEST_F(HubErrors, SaysWhenItCantRollBack) {
  setPassword();
  startHub();
  login();
  ASSERT_EQ(upload(bundleOf({.id = "demo"})).status, 202);
  ASSERT_TRUE(waitForState("demo", "running"));
  const fs::path v1 = get("/api/v1/tools/demo").body["dir"].as<std::string>();
  const auto v2 = bundleOf({.id = "demo", .version = "2.0.0", .mode = "crash"});
  fs::remove_all(v1);  // the version to go back to is gone
  ASSERT_EQ(upload(v2).status, 202);
  EXPECT_TRUE(waitUntil([&] { return logsContain("demo", "can't roll back: "); }));
}

TEST_F(HubErrors, APythonToolsOwnLibrariesComeFirst) {
  installTool({.id = "py", .restart = "never"});
  auto manifest = util::readFile(toolsDir() / "py" / "gompeifield-tool.toml").value();
  const std::string run = "[run]\n";
  manifest.insert(manifest.find(run) + run.size(), "runtime = \"python\"\n");
  write(toolsDir() / "py" / "gompeifield-tool.toml", manifest);
  // sh stands in for Python: it takes -u and a script too.
  fs::remove(toolsDir() / "py" / "bin" / "gf-test-tool");
  write(toolsDir() / "py" / "bin" / "gf-test-tool", "echo \"path $PYTHONPATH\"\n");
  fs::create_directories(toolsDir() / "py" / "lib");
  startHub({"--python", "/bin/sh", "--python-path", "/sdk", "--python-path", "/more"});
  const auto lib = (toolsDir() / "py" / "lib").string();
  EXPECT_TRUE(waitUntil([&] { return logsContain("py", "path " + lib + ":/sdk:/more"); }));
  EXPECT_EQ(stopHub(), 0);

  // With no libraries anywhere, PYTHONPATH isn't set at all.
  write(toolsDir() / "py" / "bin" / "gf-test-tool", "echo \"path ${PYTHONPATH-unset}\"\n");
  fs::remove_all(toolsDir() / "py" / "lib");
  startHub({"--python", "/bin/sh"});
  EXPECT_TRUE(waitUntil([&] { return logsContain("py", "path unset"); }));
}

TEST_F(HubErrors, TellsSystemdOnAnAbstractSocket) {
  const std::string name = "gf-notify-" + std::to_string(platform::currentProcessId());
  sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  name.copy(addr.sun_path + 1, name.size());
  const int fd = ::socket(AF_UNIX, SOCK_DGRAM, 0);
  ASSERT_GE(fd, 0);
  const auto size = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + name.size());
  ASSERT_EQ(::bind(fd, reinterpret_cast<const sockaddr*>(&addr), size), 0);
  setEnvironment("NOTIFY_SOCKET", "@" + name);
  startHub();
  char buffer[256];
  const auto n = ::recv(fd, buffer, sizeof(buffer), MSG_DONTWAIT);
  ::close(fd);
  ASSERT_GT(n, 0);
  EXPECT_EQ(std::string(buffer, static_cast<std::size_t>(n)).substr(0, 8), "READY=1\n");
  EXPECT_EQ(stopHub(), 0);

  setEnvironment("NOTIFY_SOCKET", "/" + std::string(200, 'x'));  // too long for a socket
  startHub();
  EXPECT_EQ(stopHub(), 0);
}

#endif

#ifdef GOMPEIFIELD_HAS_TLS

TEST_F(HubErrors, WarnsAboutACertificateThatEndsSoon) {
  const std::pair<int, const char*> cases[] = {{1, " expires in "}, {-1, " has expired"}};
  for (const auto& [days, expected] : cases) {
    const auto pem = tls::generateSelfSigned("t", {{"localhost"}, {"127.0.0.1"}}, days);
    write(root() / "hub.crt", pem.certificate);
    write(root() / "hub.key", pem.privateKey);
    spawnHub(
        {"--tls-cert", (root() / "hub.crt").string(), "--tls-key", (root() / "hub.key").string()});
    EXPECT_TRUE(saysInHubLog(expected));
    EXPECT_TRUE(waitUntil([&] { return fs::exists(root() / "ready.json"); }));
    EXPECT_EQ(stopHub(), 0);
  }
}

#endif

}  // namespace
}  // namespace gompeifield::testing
