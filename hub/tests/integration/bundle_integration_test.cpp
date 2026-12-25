// Tool bundles under a real hub: install, upgrade, automatic and manual
// rollback, removal, and a bundle over a tools-dir copy of the same tool.

#include "hub_harness.hpp"

namespace gompeifield::testing {
namespace {

class Bundles : public HubFixture {
 protected:
  json detail(const std::string& id) { return get("/api/v1/tools/" + id).body; }

  // Waits until the tool is at `version` and in `state`.
  ::testing::AssertionResult waitFor(const std::string& id, const std::string& version,
                                     const std::string& state, std::chrono::milliseconds t = 20s) {
    json last;
    if (waitUntil(
            [&] {
              last = detail(id);
              return last.is_object() && last.get_value_or<std::string>("version", "") == version &&
                     last.get_value_or<std::string>("state", "") == state;
            },
            t)) {
      return ::testing::AssertionSuccess();
    }
    return ::testing::AssertionFailure()
           << id << " never reached " << version << " " << state << "; last: " << last.to_string();
  }

  void installOk(const ToolSpec& spec, const json& replaces = json::null()) {
    const auto reply = upload(bundleOf(spec));
    ASSERT_EQ(reply.status, 202) << reply.body.to_string();
    EXPECT_EQ(reply.body["version"].as<std::string>(), spec.version);
    EXPECT_EQ(reply.body["replaces"], replaces);
    EXPECT_EQ(reply.body["tool"]["id"].as<std::string>(), spec.id);
  }
};

TEST_F(Bundles, InstallsANewToolThatThenRuns) {
  setPassword();
  startHub();
  login();
  installOk({.id = "demo"});
  ASSERT_TRUE(waitFor("demo", "1.0.0", "running"));
  const auto d = detail("demo");
  EXPECT_EQ(d["source"].as<std::string>(), "bundle");
  EXPECT_NE(d["dir"].as<std::string>().find("bundles"), std::string::npos);
  EXPECT_TRUE(d["previous_version"].is_null());
  EXPECT_TRUE(logsContain("demo", "installed 1.0.0 from a bundle"));
}

TEST_F(Bundles, AnUpgradeReplacesTheRunningVersion) {
  setPassword();
  startHub({"--probation-ms", "500"});
  login();
  installOk({.id = "demo"});
  ASSERT_TRUE(waitFor("demo", "1.0.0", "running"));
  const auto pid = detail("demo")["pid"].as<long>();

  installOk({.id = "demo", .version = "2.0.0"}, json("1.0.0"));
  ASSERT_TRUE(waitFor("demo", "2.0.0", "running"));
  EXPECT_NE(detail("demo")["pid"].as<long>(), pid);
  EXPECT_EQ(detail("demo")["previous_version"].as<std::string>(), "1.0.0");
  EXPECT_TRUE(waitUntil([&] { return logsContain("demo", "upgrade to 2.0.0 kept"); }));

  // The same bundle again changes nothing.
  installOk({.id = "demo", .version = "2.0.0"}, json("2.0.0"));
  EXPECT_TRUE(logsContain("demo", "bundle 2.0.0 is already installed"));
  EXPECT_EQ(detail("demo")["previous_version"].as<std::string>(), "1.0.0");
}

TEST_F(Bundles, AnUpgradeThatCrashesRollsBackOnItsOwn) {
  setPassword();
  startHub();
  login();
  installOk({.id = "demo"});
  ASSERT_TRUE(waitFor("demo", "1.0.0", "running"));
  installOk({.id = "demo", .version = "2.0.0", .mode = "crash"}, json("1.0.0"));
  ASSERT_TRUE(waitFor("demo", "1.0.0", "running"));
  const auto rollback = detail("demo")["last_rollback"];
  EXPECT_EQ(rollback["from"].as<std::string>(), "2.0.0");
  EXPECT_EQ(rollback["to"].as<std::string>(), "1.0.0");
  EXPECT_TRUE(rollback["automatic"].as<bool>());
  EXPECT_NE(rollback["reason"].as<std::string>().find("crashed"), std::string::npos);
  EXPECT_TRUE(logsContain("demo", "rolling back from 2.0.0 to 1.0.0"));
  // The failed version stays as the previous one, for a look or a retry.
  EXPECT_EQ(detail("demo")["previous_version"].as<std::string>(), "2.0.0");
}

TEST_F(Bundles, AnUpgradeThatNeverRegistersRollsBack) {
  setPassword();
  startHub();
  login();
  installOk({.id = "demo"});
  ASSERT_TRUE(waitFor("demo", "1.0.0", "running"));
  installOk({.id = "demo", .version = "2.0.0", .mode = "no-register", .startupTimeout = "1s"},
            json("1.0.0"));
  ASSERT_TRUE(waitFor("demo", "1.0.0", "running"));
  EXPECT_TRUE(detail("demo")["last_rollback"]["automatic"].as<bool>());
}

TEST_F(Bundles, ARollbackBringsBackTheConfigTheUpgradeSetAside) {
  setPassword();
  startHub();
  login();
  installOk({.id = "demo"});
  ASSERT_TRUE(waitFor("demo", "1.0.0", "running"));
  ASSERT_EQ(request("PUT", "/api/v1/tools/demo/config", R"({"exit_config_error": false})").status,
            200);
  // 2.0.0's schema has no exit_config_error, so the stored config is set
  // aside for its defaults; it crashes, and the rollback restores the config.
  installOk({.id = "demo",
             .version = "2.0.0",
             .mode = "crash",
             .configSchema = R"({"type":"object","properties":{"rate":{"type":"integer"}},)"
                             R"("additionalProperties":false})",
             .defaultConfig = R"({"rate": 3})"},
            json("1.0.0"));
  ASSERT_TRUE(waitFor("demo", "1.0.0", "running"));
  const auto config = get("/api/v1/tools/demo/config").body;
  EXPECT_EQ(config["config"], json::parse(R"({"exit_config_error": false})")) << config.to_string();
  EXPECT_TRUE(logsContain("demo", "restored the config that the upgrade had set aside"));
}

TEST_F(Bundles, RollsBackAndForwardByRequest) {
  setPassword();
  installTool({.id = "folder-tool"});
  startHub({"--probation-ms", "200"});
  login();
  installOk({.id = "demo"});
  ASSERT_TRUE(waitFor("demo", "1.0.0", "running"));
  EXPECT_EQ(request("POST", "/api/v1/tools/demo/rollback").status, 409);  // nothing before 1.0.0

  installOk({.id = "demo", .version = "2.0.0"}, json("1.0.0"));
  ASSERT_TRUE(waitFor("demo", "2.0.0", "running"));
  const auto back = request("POST", "/api/v1/tools/demo/rollback");
  ASSERT_EQ(back.status, 202) << back.body.to_string();
  ASSERT_TRUE(waitFor("demo", "1.0.0", "running"));
  EXPECT_FALSE(detail("demo")["last_rollback"]["automatic"].as<bool>());
  // A second rollback goes forward again.
  ASSERT_EQ(request("POST", "/api/v1/tools/demo/rollback").status, 202);
  ASSERT_TRUE(waitFor("demo", "2.0.0", "running"));

  EXPECT_EQ(request("POST", "/api/v1/tools/folder-tool/rollback").status, 409);
  EXPECT_EQ(request("POST", "/api/v1/tools/nope/rollback").status, 404);
  clearCookie();
  EXPECT_EQ(request("POST", "/api/v1/tools/demo/rollback").status, 401);
}

TEST_F(Bundles, ABundleOverridesTheToolsDirCopyUntilItsRemoved) {
  setPassword();
  installTool({.id = "demo", .version = "1.0.0"});
  startHub({"--probation-ms", "200"});
  login();
  ASSERT_TRUE(waitFor("demo", "1.0.0", "running"));
  EXPECT_EQ(detail("demo")["source"].as<std::string>(), "folder");
  EXPECT_EQ(request("DELETE", "/api/v1/tools/demo").status, 409);  // remove it from its folder

  installOk({.id = "demo", .version = "5.0.0"}, json("1.0.0"));
  ASSERT_TRUE(waitFor("demo", "5.0.0", "running"));
  EXPECT_EQ(detail("demo")["source"].as<std::string>(), "bundle");

  // Still there after a restart: the bundle wins at startup too.
  stopHub();
  startHub({"--probation-ms", "200"});
  login();
  ASSERT_TRUE(waitFor("demo", "5.0.0", "running"));

  const auto removed = request("DELETE", "/api/v1/tools/demo");
  ASSERT_EQ(removed.status, 202) << removed.body.to_string();
  ASSERT_TRUE(waitFor("demo", "1.0.0", "running"));
  EXPECT_EQ(detail("demo")["source"].as<std::string>(), "folder");
}

TEST_F(Bundles, AFirstBundleOverAFolderCopyThatCrashesGoesBackToTheCopy) {
  setPassword();
  installTool({.id = "demo", .version = "1.0.0"});
  startHub();
  login();
  ASSERT_TRUE(waitFor("demo", "1.0.0", "running"));
  installOk({.id = "demo", .version = "5.0.0", .mode = "crash"}, json("1.0.0"));
  ASSERT_TRUE(waitFor("demo", "1.0.0", "running"));
  EXPECT_EQ(detail("demo")["source"].as<std::string>(), "folder");
  EXPECT_FALSE(std::filesystem::exists(dataDir() / "bundles" / "demo"));
}

TEST_F(Bundles, RemovingTheOnlyCopyRemovesTheTool) {
  setPassword();
  startHub();
  login();
  installOk({.id = "demo"});
  ASSERT_TRUE(waitFor("demo", "1.0.0", "running"));
  EXPECT_EQ(request("DELETE", "/api/v1/tools/demo").status, 204);
  ASSERT_TRUE(waitUntil([&] { return get("/api/v1/tools/demo").status == 404; }));
  EXPECT_FALSE(std::filesystem::exists(dataDir() / "bundles" / "demo"));
  EXPECT_EQ(request("DELETE", "/api/v1/tools/demo").status, 404);
  stopHub();
  startHub();
  EXPECT_EQ(get("/api/v1/tools/demo").status, 404);
}

TEST_F(Bundles, RefusesBadBundlesAndBadRequests) {
  setPassword();
  startHub();
  EXPECT_EQ(upload(bundleOf({.id = "demo"})).status, 401);
  login();

  const auto notZip = upload("this isn't a zip");
  EXPECT_EQ(notZip.status, 422);
  EXPECT_NE(notZip.body["errors"][0]["message"].as<std::string>().find("not a zip"),
            std::string::npos);

  ToolSpec bad{.id = "demo"};
  bad.defaultConfig = R"({"exit_config_error": "yes"})";
  const auto badDefault = upload(bundleOf(bad));
  EXPECT_EQ(badDefault.status, 422);
  EXPECT_EQ(badDefault.body["errors"][0]["path"].as<std::string>(), "gompeifield-tool.toml");

  EXPECT_EQ(upload(bundleOf({.id = "demo"}), "application/json").status, 415);
  EXPECT_EQ(upload("").status, 400);
  EXPECT_EQ(get("/api/v1/tools").body.size(), 0U);
}

TEST_F(Bundles, RefusesBodiesOverTheLimits) {
  setPassword();
  startHub({"--max-bundle-bytes", "1000"});
  login();
  EXPECT_EQ(get("/api/v1/hub").body["max_bundle_bytes"].as<int>(), 1000);
  // Small enough to sit in the socket buffers, so the 413 is read back.
  EXPECT_EQ(upload(std::string(2000, 'x')).status, 413);
  // Other routes keep their 1 MiB limit, checked before the body is read; a
  // client may see the 413 or a failed write.
  httplib::Headers headers{{"Cookie", cookie()}};
  const auto result =
      client().Put("/api/v1/field", headers, std::string((1U << 20U) + 1, ' '), "application/json");
  EXPECT_TRUE(!result || result->status == 413) << (result ? result->status : 0);
}

TEST_F(Bundles, LifecycleWaitsWhileAnUpgradeIsUnderWay) {
  setPassword();
  startHub();
  login();
  installOk({.id = "demo", .mode = "ignore-shutdown", .shutdownTimeout = "8s"});
  ASSERT_TRUE(waitFor("demo", "1.0.0", "running"));
  // Both bundles made first: packing is slow on a loaded machine (an ASan
  // build's test tool is large), and the checks below must land inside the
  // upgrade's wait.
  const auto v2 = bundleOf({.id = "demo", .version = "2.0.0"});
  const auto v3 = bundleOf({.id = "demo", .version = "3.0.0"});
  ASSERT_EQ(upload(v2).status, 202);
  // 1.0.0 ignores the shutdown message, so the swap waits out its 8 s.
  EXPECT_EQ(request("POST", "/api/v1/tools/demo/start").status, 409);
  EXPECT_EQ(upload(v3).status, 409);
  EXPECT_EQ(request("POST", "/api/v1/tools/demo/rollback").status, 409);
  EXPECT_TRUE(detail("demo")["upgrading"].as<bool>());
  ASSERT_TRUE(waitFor("demo", "2.0.0", "running"));
  EXPECT_FALSE(detail("demo")["upgrading"].as<bool>());
}

TEST_F(Bundles, APythonToolNeedsTheHubsPython) {
  setPassword();
  const auto dir = toolsDir() / "py";
  std::filesystem::create_directories(dir);
  std::ofstream(dir / "gompeifield-tool.toml")
      << "[tool]\nid = \"py\"\nname = \"Py\"\nversion = \"1.0.0\"\nsdk_version = \"1\"\n"
         "[run]\nruntime = \"python\"\nplatforms = [\"linux-x86_64\", \"windows-x86_64\"]\n"
         "entrypoint.linux-x86_64 = \"main.py\"\nentrypoint.windows-x86_64 = \"main.py\"\n"
         "restart = \"never\"\n"
         "[config]\nschema = \"s.json\"\ndefault = \"d.json\"\n";
  std::ofstream(dir / "main.py") << "print('hi')\n";
  std::ofstream(dir / "s.json") << R"({"type":"object"})";
  std::ofstream(dir / "d.json") << "{}";
  startHub();
  ASSERT_TRUE(waitUntil([&] { return detail("py")["state"].as<std::string>() == "crashed"; }));
  EXPECT_NE(detail("py")["reason"].as<std::string>().find("no Python runtime"), std::string::npos);
}

}  // namespace
}  // namespace gompeifield::testing
