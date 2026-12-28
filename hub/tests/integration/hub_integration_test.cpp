// End-to-end tests: a real gompeifieldd supervising gf-test-tool processes.
// See docs/TESTING-AND-CI.md (integration tests).

#include <networktables/IntegerTopic.h>
#include <networktables/NetworkTableInstance.h>
#include <networktables/StringTopic.h>

#include <fstream>

#include "hub_harness.hpp"

#ifdef GOMPEIFIELD_HAS_TLS
#include "gompeifield/tls/certificate.hpp"
#endif

namespace gompeifield::testing {
namespace {

using HubIntegration = HubFixture;

TEST_F(HubIntegration, StartsRegistersAndReportsTools) {
  installTool({.id = "alpha"});
  startHub();
  ASSERT_TRUE(waitForState("alpha", "running"));

  const auto hub = get("/api/v1/hub");
  EXPECT_EQ(hub.status, 200);
  EXPECT_EQ(hub.body["nt4_port"].as<int>(), ntPort());
  EXPECT_EQ(hub.body["field_version"].as<int>(), 1);

  const auto list = get("/api/v1/tools");
  ASSERT_EQ(list.status, 200);
  ASSERT_EQ(list.body.size(), 1U);
  EXPECT_EQ(list.body[0]["id"].as<std::string>(), "alpha");

  const auto detail = get("/api/v1/tools/alpha");
  EXPECT_TRUE(detail.body["pid"].is_int64() || detail.body["pid"].is_uint64());
  EXPECT_EQ(detail.body["manifest"]["tool"]["id"].as<std::string>(), "alpha");
  EXPECT_EQ(get("/api/v1/tools/nope").status, 404);

  // stdout, SDK log messages and hub notes all reach the log store.
  EXPECT_TRUE(waitUntil([&] { return logsContain("alpha", "test tool starting in mode normal"); }));
  EXPECT_TRUE(waitUntil([&] { return logsContain("alpha", "sdk log: applied config 1"); }));
  EXPECT_TRUE(logsContain("alpha", "registered"));
  EXPECT_EQ(get("/api/v1/tools/alpha/logs?level=loud").status, 400);
  EXPECT_EQ(get("/api/v1/tools/alpha/logs?since=yesterday").status, 400);

  EXPECT_EQ(stopHub(), 0);
}

TEST_F(HubIntegration, PublishesHubAndToolTopicsOverNt4) {
  installTool({.id = "alpha"});
  startHub();
  ASSERT_TRUE(waitForState("alpha", "running"));

  auto nt = nt::NetworkTableInstance::Create();
  nt.SetServer("127.0.0.1", static_cast<unsigned int>(ntPort()));
  nt.StartClient4("integration-test");
  auto version = nt.GetStringTopic("/GompeiField/hub/version").Subscribe("");
  auto state = nt.GetStringTopic("/GompeiField/hub/tools/alpha/state").Subscribe("");
  auto fieldVersion = nt.GetIntegerTopic("/GompeiField/hub/field/version").Subscribe(0);
  auto counter = nt.GetIntegerTopic("/GompeiField/alpha/counter").Subscribe(0);

  EXPECT_TRUE(waitUntil([&] { return !version.Get().empty(); }));
  EXPECT_TRUE(waitUntil([&] { return state.Get() == "running"; })) << state.Get();
  EXPECT_TRUE(waitUntil([&] { return fieldVersion.Get() == 1; }));
  EXPECT_TRUE(waitUntil([&] { return counter.Get() > 2; })) << "tool counter " << counter.Get();

  version = {};
  state = {};
  fieldVersion = {};
  counter = {};
  nt::NetworkTableInstance::Destroy(nt);
}

TEST_F(HubIntegration, WritesNeedTheFieldPassword) {
  installTool({.id = "alpha"});
  startHub();
  ASSERT_TRUE(waitForState("alpha", "running"));

  // No password set yet: nobody can log in, and writes are refused.
  EXPECT_EQ(request("POST", "/api/v1/tools/alpha/restart").status, 401);
  EXPECT_EQ(request("POST", "/api/v1/session", R"({"password":"anything"})").status, 401);
  stopHub();

  setPassword();
  startHub();
  EXPECT_EQ(request("POST", "/api/v1/session", R"({"password":"wrong"})").status, 401);
  EXPECT_EQ(request("POST", "/api/v1/session", "not json").status, 400);
  login();
  EXPECT_EQ(request("POST", "/api/v1/tools/alpha/restart").status, 202);
  EXPECT_EQ(request("DELETE", "/api/v1/session").status, 204);
  EXPECT_EQ(request("POST", "/api/v1/tools/alpha/restart").status, 401);
  clearCookie();
  EXPECT_EQ(
      request("POST", "/api/v1/tools/alpha/restart", {}, {{"Cookie", "gf_session=forged"}}).status,
      401);
}

TEST_F(HubIntegration, ValidatesAndDeliversConfig) {
  installTool({.id = "alpha"});
  setPassword();
  startHub();
  login();
  ASSERT_TRUE(waitForState("alpha", "running"));

  const auto current = get("/api/v1/tools/alpha/config");
  EXPECT_EQ(current.status, 200);
  EXPECT_EQ(current.body["version"].as<int>(), 1);

  const auto invalid =
      request("PUT", "/api/v1/tools/alpha/config", R"({"exit_config_error": "yes"})");
  EXPECT_EQ(invalid.status, 422);
  ASSERT_TRUE(invalid.body.contains("errors"));
  EXPECT_EQ(invalid.body["errors"][0]["path"].as<std::string>(), "/exit_config_error");

  const auto ok = request("PUT", "/api/v1/tools/alpha/config", R"({"exit_config_error": false})",
                          {{"If-Match", "\"1\""}});
  EXPECT_EQ(ok.status, 200);
  EXPECT_EQ(ok.body["version"].as<int>(), 2);
  EXPECT_TRUE(waitUntil([&] { return logsContain("alpha", "configured version 2"); }));

  const auto stale = request("PUT", "/api/v1/tools/alpha/config", R"({})", {{"If-Match", "1"}});
  EXPECT_EQ(stale.status, 412);
  EXPECT_EQ(request("PUT", "/api/v1/tools/alpha/config", R"({})", {{"If-Match", "abc"}}).status,
            400);

  // The new config survives a hub restart.
  stopHub();
  startHub();
  EXPECT_EQ(get("/api/v1/tools/alpha/config").body["version"].as<int>(), 2);
}

TEST_F(HubIntegration, CallsActions) {
  installTool({.id = "alpha"});
  setPassword();
  startHub();
  login();
  ASSERT_TRUE(waitForState("alpha", "running"));

  const auto echo = request("POST", "/api/v1/tools/alpha/actions/echo", R"({"n": 7})");
  EXPECT_EQ(echo.status, 200);
  EXPECT_TRUE(echo.body["ok"].as<bool>());
  EXPECT_EQ(echo.body["data"]["n"].as<int>(), 7);

  const auto fail = request("POST", "/api/v1/tools/alpha/actions/fail");
  EXPECT_EQ(fail.status, 200);
  EXPECT_FALSE(fail.body["ok"].as<bool>());

  EXPECT_EQ(request("POST", "/api/v1/tools/alpha/actions/echo", R"({"n": "x"})").status, 422);
  EXPECT_EQ(request("POST", "/api/v1/tools/alpha/actions/nope").status, 404);
  EXPECT_EQ(request("POST", "/api/v1/tools/alpha/actions/slow").status, 504);

  EXPECT_EQ(request("POST", "/api/v1/tools/alpha/stop").status, 202);
  ASSERT_TRUE(waitForState("alpha", "stopped"));
  EXPECT_EQ(request("POST", "/api/v1/tools/alpha/actions/echo").status, 409);
}

TEST_F(HubIntegration, CrashLoopEndsDisabledAndEnableRetries) {
  installTool({.id = "crashy", .mode = "crash"});
  setPassword();
  startHub();
  login();
  // 5 crashes, 100-400 ms apart, then the hub gives up.
  ASSERT_TRUE(waitForState("crashy", "disabled", 20s));
  const auto detail = get("/api/v1/tools/crashy");
  EXPECT_FALSE(detail.body.get_value_or<std::string>("reason", "").empty());
  EXPECT_TRUE(logsContain("crashy", "crashing on purpose"));
  EXPECT_TRUE(logsContain("crashy", "process exited with code 3"));

  EXPECT_EQ(request("POST", "/api/v1/tools/crashy/start").status, 409);
  // enable() clears the crash loop and leaves the tool stopped; start runs it.
  EXPECT_EQ(request("POST", "/api/v1/tools/crashy/enable").status, 202);
  ASSERT_TRUE(waitForState("crashy", "stopped"));
  EXPECT_EQ(request("POST", "/api/v1/tools/crashy/start").status, 202);
  EXPECT_TRUE(waitUntil([&] {
    const auto state = toolState("crashy");
    return state == "starting" || state == "registering" || state == "crashed";
  }));
}

TEST_F(HubIntegration, ConfigErrorWaitsForAConfigChange) {
  installTool({.id = "picky", .defaultConfig = R"({"exit_config_error": true})"});
  setPassword();
  startHub();
  login();
  ASSERT_TRUE(waitForState("picky", "config-error"));
  // It stays there: no restarts until the config changes.
  std::this_thread::sleep_for(1s);
  EXPECT_EQ(toolState("picky"), "config-error");

  EXPECT_EQ(request("PUT", "/api/v1/tools/picky/config", R"({"exit_config_error": false})").status,
            200);
  EXPECT_TRUE(waitForState("picky", "running"));
}

TEST_F(HubIntegration, UnresponsiveToolIsDegradedThenRestarted) {
  installTool({.id = "hangs", .mode = "hang"});
  startHub();
  // 200 ms heartbeats: degraded after 3 missed, killed after 10.
  ASSERT_TRUE(waitForState("hangs", "degraded"));
  EXPECT_TRUE(waitUntil([&] { return logsContain("hangs", "ending the process"); }));
  EXPECT_TRUE(waitUntil([&] { return logsContain("hangs", "started, pid"); }));
  EXPECT_TRUE(waitUntil([&] {
    const auto reply = get("/api/v1/tools/hangs/logs?limit=10000");
    int starts = 0;
    for (const auto& line : reply.body.array_range()) {
      starts += line["message"].as<std::string>().rfind("started, pid", 0) == 0 ? 1 : 0;
    }
    return starts >= 2;
  }));
}

TEST_F(HubIntegration, StopKillsAToolThatIgnoresShutdownAndItsChildren) {
  installTool({.id = "stubborn", .mode = "ignore-shutdown", .shutdownTimeout = "1s"});
  setPassword();
  startHub();
  login();
  ASSERT_TRUE(waitForState("stubborn", "running"));
  const auto pidFile = dataDir() / "tools/stubborn/data/grandchild.pid";
  ASSERT_TRUE(waitUntil([&] { return std::filesystem::exists(pidFile); }));
  long grandchild = 0;
  std::ifstream(pidFile) >> grandchild;
  ASSERT_GT(grandchild, 0);
  const auto toolPid = get("/api/v1/tools/stubborn").body["pid"].as<long>();
  EXPECT_TRUE(platform::processExists(grandchild));

  EXPECT_EQ(request("POST", "/api/v1/tools/stubborn/stop").status, 202);
  ASSERT_TRUE(waitForState("stubborn", "stopped", 5s));
  EXPECT_TRUE(logsContain("stubborn", "shutdown requested"));
  EXPECT_TRUE(waitUntil([&] { return !platform::processExists(toolPid); }));
  EXPECT_TRUE(waitUntil([&] { return !platform::processExists(grandchild); }))
      << "grandchild " << grandchild << " survived";
}

TEST_F(HubIntegration, StartupTimeoutAndBadRegistrationsCrash) {
  installTool({.id = "silent", .mode = "no-register", .startupTimeout = "1s", .restart = "never"});
  installTool({.id = "liar", .mode = "bad-sha", .startupTimeout = "1s", .restart = "never"});
  startHub();
  EXPECT_TRUE(waitForState("silent", "crashed"));
  EXPECT_TRUE(waitForState("liar", "crashed"));
  EXPECT_TRUE(logsContain("liar", "manifest_sha256 doesn't match"));
}

TEST_F(HubIntegration, RejectsUnknownToolTokens) {
  startHub();
  httplib::ws::WebSocketClient ws(wsUrl(), {{"Authorization", "Bearer not-a-token"}});
  secure(ws);
  const auto result = ws.connect();
  EXPECT_FALSE(static_cast<bool>(result));
  EXPECT_EQ(result.status(), 401);
}

TEST_F(HubIntegration, BroadcastsEventsToSubscribers) {
  installTool({.id = "alpha"});
  setPassword();
  startHub();
  login();
  ASSERT_TRUE(waitForState("alpha", "running"));

  httplib::ws::WebSocketClient ws(wsUrl());
  secure(ws);
  ASSERT_TRUE(static_cast<bool>(ws.connect()));
  ws.set_read_timeout(0, 200'000);
  EXPECT_EQ(request("POST", "/api/v1/tools/alpha/restart").status, 202);

  std::set<std::string> seen;
  const auto deadline = std::chrono::steady_clock::now() + 10s;
  std::string text;
  while (std::chrono::steady_clock::now() < deadline && !seen.count("tool.state:running")) {
    if (ws.read(text) != httplib::ws::ReadResult::Text) {
      continue;
    }
    const auto message = json::parse(text);
    if (message["type"].as<std::string>() != "event") {
      continue;
    }
    const auto event = message["event"].as<std::string>();
    seen.insert(event);
    if (event == "tool.state") {
      seen.insert("tool.state:" + message["data"]["state"].as<std::string>());
    }
  }
  EXPECT_TRUE(seen.count("tool.state:stopping")) << "no stopping event";
  EXPECT_TRUE(seen.count("tool.state:running")) << "no running event";
  EXPECT_TRUE(seen.count("tool.log"));
  ws.close();
}

TEST_F(HubIntegration, FieldConfigIsVersionedAndPushedToTools) {
  installTool({.id = "alpha"});
  setPassword();
  startHub();
  login();
  ASSERT_TRUE(waitForState("alpha", "running"));

  auto field = get("/api/v1/field").body;
  EXPECT_EQ(field["version"].as<int>(), 1);
  EXPECT_EQ(request("PUT", "/api/v1/field", field.to_string()).status, 409);  // must be 2
  field["version"] = 2;
  auto bad = field;
  bad["field"]["season"] = 1999;
  const auto invalid = request("PUT", "/api/v1/field", bad.to_string());
  EXPECT_EQ(invalid.status, 422);
  EXPECT_EQ(invalid.body["errors"][0]["path"].as<std::string>(), "/field/season");

  EXPECT_EQ(request("PUT", "/api/v1/field", field.to_string()).status, 200);
  EXPECT_EQ(get("/api/v1/hub").body["field_version"].as<int>(), 2);
  EXPECT_TRUE(waitUntil([&] { return logsContain("alpha", "field version 2"); }));
}

TEST_F(HubIntegration, StartsToolsAfterTheirDependencies) {
  installTool({.id = "base"});
  installTool({.id = "upper", .dependsOn = {"base"}});
  startHub();
  ASSERT_TRUE(waitForState("upper", "running"));
  const auto timeOf = [&](const std::string& id, const std::string& text) {
    // Keep the reply alive: a range-for over a temporary's member dangles.
    const auto reply = get("/api/v1/tools/" + id + "/logs?limit=10000");
    for (const auto& line : reply.body.array_range()) {
      if (line["message"].as<std::string>().rfind(text, 0) == 0) {
        return line["time"].as<std::string>();
      }
    }
    return std::string("?");
  };
  // RFC 3339 UTC with fixed width sorts in time order.
  EXPECT_LE(timeOf("base", "registered"), timeOf("upper", "started, pid"));
}

TEST_F(HubIntegration, RemembersDisabledToolsAcrossRestarts) {
  installTool({.id = "alpha"});
  setPassword();
  startHub();
  login();
  ASSERT_TRUE(waitForState("alpha", "running"));
  EXPECT_EQ(request("POST", "/api/v1/tools/alpha/disable").status, 202);
  ASSERT_TRUE(waitForState("alpha", "disabled"));
  stopHub();
  startHub();
  std::this_thread::sleep_for(500ms);
  EXPECT_EQ(toolState("alpha"), "disabled");
}

TEST_F(HubIntegration, RecordsNtToWpilog) {
  installTool({.id = "alpha"});
  setPassword();
  startHub();
  login();
  ASSERT_TRUE(waitForState("alpha", "running"));
  EXPECT_EQ(request("POST", "/api/v1/recording/stop").body["active"].as<bool>(), false);
  const auto started = request("POST", "/api/v1/recording/start");
  ASSERT_EQ(started.status, 200);
  EXPECT_EQ(request("POST", "/api/v1/recording/start").status, 409);
  const auto file = dataDir() / "recordings" / started.body["file"].as<std::string>();
  std::this_thread::sleep_for(1s);
  EXPECT_TRUE(get("/api/v1/recording").body["active"].as<bool>());
  const auto stopped = request("POST", "/api/v1/recording/stop");
  EXPECT_FALSE(stopped.body["active"].as<bool>());
  ASSERT_TRUE(std::filesystem::exists(file)) << file;
  const auto contents = util::readFile(file).value_or("");
  EXPECT_EQ(contents.substr(0, 6), "WPILOG");
  std::string names;
  for (std::size_t at = contents.find("NT:"); at != std::string::npos;
       at = contents.find("NT:", at + 1)) {
    names += contents.substr(at, 40) + " | ";
  }
  EXPECT_NE(contents.find("NT:/GompeiField/alpha/counter"), std::string::npos) << names;
}

TEST_F(HubIntegration, CleanShutdownStopsEveryTool) {
  installTool({.id = "alpha"});
  installTool({.id = "beta"});
  startHub();
  ASSERT_TRUE(waitForState("alpha", "running"));
  ASSERT_TRUE(waitForState("beta", "running"));
  const auto alpha = get("/api/v1/tools/alpha").body["pid"].as<long>();
  const auto beta = get("/api/v1/tools/beta").body["pid"].as<long>();
  EXPECT_EQ(stopHub(), 0);
  EXPECT_FALSE(platform::processExists(alpha));
  EXPECT_FALSE(platform::processExists(beta));
  EXPECT_FALSE(std::filesystem::exists(root() / "ready.json"));
}

TEST_F(HubIntegration, ShutdownKeepsToolsConnectedUntilTheirTurn) {
  installTool({.id = "base"});
  // It holds up the shutdown for 1 s, many heartbeats of base's.
  installTool({.id = "top", .mode = "wont-stop", .shutdownTimeout = "1s", .dependsOn = {"base"}});
  startHub();
  ASSERT_TRUE(waitForState("top", "running"));
  EXPECT_EQ(stopHub(), 0);
  std::string log;
  for (const auto& line : hubLog()) {
    log += line + "\n";
  }
  const auto topStopped = log.find("top: stopped", log.find("top: stopping"));
  const auto baseStopping = log.find("base: stopping");
  ASSERT_NE(topStopped, std::string::npos);
  ASSERT_NE(baseStopping, std::string::npos);
  EXPECT_LT(topStopped, baseStopping);  // dependents first
  EXPECT_NE(log.find("base: stopped", baseStopping), std::string::npos);
  EXPECT_EQ(log.find("base: crashed"), std::string::npos);
}

TEST_F(HubIntegration, ToolsDieWithAKilledHub) {
  installTool({.id = "alpha"});
  startHub();
  ASSERT_TRUE(waitForState("alpha", "running"));
  const auto pid = get("/api/v1/tools/alpha").body["pid"].as<long>();
  killHub();
  EXPECT_TRUE(waitUntil([&] { return !platform::processExists(pid); }))
      << "tool " << pid << " outlived the hub";
}

TEST_F(HubIntegration, ReportsSessionStateAndSchemas) {
  installTool({.id = "alpha"});
  startHub();
  auto session = get("/api/v1/session");
  EXPECT_EQ(session.status, 200);
  EXPECT_FALSE(session.body["authenticated"].as<bool>());
  EXPECT_FALSE(session.body["password_set"].as<bool>());
  stopHub();

  setPassword();
  startHub();
  EXPECT_TRUE(get("/api/v1/session").body["password_set"].as<bool>());
  login();
  EXPECT_TRUE(get("/api/v1/session").body["authenticated"].as<bool>());

  const auto schema = get("/api/v1/tools/alpha/config/schema");
  EXPECT_EQ(schema.status, 200);
  EXPECT_EQ(schema.body["properties"]["exit_config_error"]["type"].as<std::string>(), "boolean");
  EXPECT_EQ(get("/api/v1/tools/nope/config/schema").status, 404);
  const auto field = get("/api/v1/field/schema");
  EXPECT_EQ(field.status, 200);
  EXPECT_TRUE(field.body["properties"].contains("teams"));
}

TEST_F(HubIntegration, RejectsAPanelForATopicItDoesntPublish) {
  installTool({.id = "alpha"});
  const auto manifest = toolsDir() / "alpha" / "gompeifield-tool.toml";
  auto text = util::readFile(manifest).value();
  text +=
      "\n[[ui.panels]]\nid = \"main\"\nlabel = \"Main\"\n"
      "[[ui.panels.widgets]]\nkind = \"value\"\ntopic = \"not-published\"\n";
  ASSERT_TRUE(util::writeFileAtomic(manifest, text));
  startHub();
  EXPECT_EQ(get("/api/v1/tools/alpha").status, 404) << "a tool with a bad panel isn't installed";
  const auto root = client().Get("/");
  ASSERT_TRUE(static_cast<bool>(root));
  EXPECT_NE(root->body.find("dashboard app"), std::string::npos);
}

#ifdef GOMPEIFIELD_HAS_TLS

TEST_F(HubIntegration, ServesHttpsWithItsOwnCertificate) {
  installTool({.id = "alpha"});
  setPassword();
  startHub();
  ASSERT_EQ(scheme(), "https");
  // The tool verified the hub with GOMPEIFIELD_HUB_CA to get this far.
  ASSERT_TRUE(waitForState("alpha", "running"));

  const auto pem = util::readFile(caFile());
  ASSERT_TRUE(pem.has_value());
  const auto fingerprint = tls::fingerprintSha256(*pem);
  ASSERT_FALSE(fingerprint.empty());
  const auto hub = get("/api/v1/hub");
  EXPECT_TRUE(hub.body["tls"]["enabled"].as<bool>());
  EXPECT_EQ(hub.body["tls"]["fingerprint_sha256"].as<std::string>(), fingerprint);
  EXPECT_EQ(ready()["tls_fingerprint"].as<std::string>(), fingerprint);

  const auto login =
      request("POST", "/api/v1/session", std::string("{\"password\":\"") + kPassword + "\"}");
  ASSERT_EQ(login.status, 204);
  EXPECT_NE(login.headers.find("Set-Cookie")->second.find("; Secure"), std::string::npos);

  // A client that doesn't trust this certificate gets nowhere.
  httplib::Client untrusting(baseUrl());
  untrusting.enable_server_certificate_verification(true);
  untrusting.set_ca_cert_path((root() / "missing.pem").string());
  EXPECT_FALSE(static_cast<bool>(untrusting.Get("/api/v1/hub")));
  // Neither does plain HTTP on the HTTPS port.
  httplib::Client plain("http://127.0.0.1:" + std::to_string(httpPort()));
  plain.set_read_timeout(2, 0);
  const auto plainResult = plain.Get("/api/v1/hub");
  EXPECT_TRUE(!plainResult || plainResult->status >= 400);

  // Same certificate (and fingerprint) after a restart.
  stopHub();
  startHub();
  EXPECT_EQ(get("/api/v1/hub").body["tls"]["fingerprint_sha256"].as<std::string>(), fingerprint);
}

TEST_F(HubIntegration, UsesAProvidedCertificate) {
  const auto pem = tls::generateSelfSigned("operator cert", {{"localhost"}, {"127.0.0.1"}}, 30);
  const auto cert = root() / "operator" / "hub.crt";
  const auto key = root() / "operator" / "hub.key";
  ASSERT_TRUE(util::writeFileAtomic(cert, pem.certificate));
  ASSERT_TRUE(util::writeFileAtomic(key, pem.privateKey, nullptr, util::FileAccess::kOwnerOnly));
  installTool({.id = "alpha"});
  setCaFile(cert);
  startHub({"--tls-cert", cert.string(), "--tls-key", key.string()});
  ASSERT_TRUE(waitForState("alpha", "running"));
  EXPECT_EQ(get("/api/v1/hub").body["tls"]["fingerprint_sha256"].as<std::string>(),
            tls::fingerprintSha256(pem.certificate));
  EXPECT_FALSE(std::filesystem::exists(dataDir() / "tls"));
}

TEST_F(HubIntegration, RefusesToStartWithAMismatchedKey) {
  const auto a = tls::generateSelfSigned("a", {{"localhost"}, {}}, 1);
  const auto b = tls::generateSelfSigned("b", {{"localhost"}, {}}, 1);
  ASSERT_TRUE(util::writeFileAtomic(root() / "a.crt", a.certificate));
  ASSERT_TRUE(util::writeFileAtomic(root() / "b.key", b.privateKey));
  EXPECT_EQ(runHubToExit({"--tls-cert", (root() / "a.crt").string(), "--tls-key",
                          (root() / "b.key").string()}),
            1);
  EXPECT_EQ(runHubToExit({"--tls-cert", (root() / "a.crt").string()}), 2);  // key missing
}

TEST_F(HubIntegration, NoTlsServesPlainHttp) {
  installTool({.id = "alpha"});
  startHub({"--no-tls"});
  EXPECT_EQ(scheme(), "http");
  ASSERT_TRUE(waitForState("alpha", "running"));
  EXPECT_FALSE(get("/api/v1/hub").body["tls"]["enabled"].as<bool>());
}

#endif  // GOMPEIFIELD_HAS_TLS

}  // namespace
}  // namespace gompeifield::testing
