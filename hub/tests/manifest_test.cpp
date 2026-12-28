#include "gompeifield/manifest/manifest.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using gompeifield::manifest::LoadResult;
using gompeifield::manifest::ManifestLoader;
using gompeifield::manifest::RestartPolicy;
using std::chrono::milliseconds;

const ManifestLoader& loader() {
  static const ManifestLoader instance;
  return instance;
}

// A valid manifest built from parts, so each test changes only what it needs.
struct Parts {
  std::string tool = R"(
[tool]
id = "test-tool"
name = "Test Tool"
version = "1.2.3"
sdk_version = "1"
)";
  std::string run = R"(
[run]
platforms = ["linux-x86_64", "windows-x86_64"]
entrypoint.linux-x86_64 = "bin/test-tool"
entrypoint.windows-x86_64 = "bin/test-tool.exe"
)";
  std::string config = R"(
[config]
schema = "config.schema.json"
)";
  std::string extra;

  [[nodiscard]] std::string toml() const { return tool + run + config + extra; }
};

LoadResult load(const Parts& parts) { return loader().loadString(parts.toml()); }

bool hasIssue(const LoadResult& result, std::string_view pathPrefix, std::string_view text = {}) {
  return std::any_of(result.issues.begin(), result.issues.end(), [&](const auto& issue) {
    return issue.path.rfind(pathPrefix, 0) == 0 &&
           (text.empty() || issue.message.find(text) != std::string::npos);
  });
}

std::string dump(const LoadResult& result) { return result.describe("manifest"); }

TEST(Manifest, LoadsHelloField) {
  const auto result = loader().loadFile(GF_SOURCE_DIR "/tools/hellofield/gompeifield-tool.toml");
  ASSERT_TRUE(result.ok()) << dump(result);
  const auto& m = *result.manifest;
  EXPECT_EQ(m.id, "hellofield");
  EXPECT_EQ(m.version, "0.1.0");
  EXPECT_EQ(m.sdkVersion, "1");
  EXPECT_EQ(m.platforms.size(), 2U);
  EXPECT_EQ(m.entrypoints.at("windows-x86_64"), "bin/hellofield.exe");
  EXPECT_EQ(m.startupTimeout, milliseconds{15'000});
  EXPECT_EQ(m.shutdownTimeout, milliseconds{5'000});
  EXPECT_EQ(m.restart, RestartPolicy::kOnFailure);
  ASSERT_EQ(m.publishes.size(), 2U);
  EXPECT_EQ(resolveTopic(m, m.publishes[1]), "/GompeiField/hellofield/pose");
  EXPECT_EQ(m.publishes[1].type, "struct:Pose2d");
  ASSERT_EQ(m.subscribes.size(), 1U);
  EXPECT_EQ(resolveTopic(m, m.subscribes[0]), "/GompeiField/hub/field/version");
  EXPECT_EQ(m.json["actions"][0]["id"].as<std::string>(), "reset-counter");
}

TEST(Manifest, MinimalManifestGetsDefaults) {
  const auto result = loader().loadFile(GF_FIXTURES_DIR "/minimal.toml");
  ASSERT_TRUE(result.ok()) << dump(result);
  EXPECT_EQ(result.manifest->startupTimeout, milliseconds{15'000});
  EXPECT_EQ(result.manifest->shutdownTimeout, milliseconds{5'000});
  EXPECT_EQ(result.manifest->restart, RestartPolicy::kOnFailure);
  EXPECT_TRUE(result.manifest->dependsOn.empty());
}

TEST(Manifest, ReadsRunOptions) {
  Parts parts;
  parts.run += R"(
args = ["--fast"]
startup_timeout = "30s"
shutdown_timeout = "500ms"
restart = "always"
)";
  parts.extra = R"(
[requires]
depends_on = ["fieldradio"]
)";
  const auto result = load(parts);
  ASSERT_TRUE(result.ok()) << dump(result);
  EXPECT_EQ(result.manifest->args, std::vector<std::string>{"--fast"});
  EXPECT_EQ(result.manifest->startupTimeout, milliseconds{30'000});
  EXPECT_EQ(result.manifest->shutdownTimeout, milliseconds{500});
  EXPECT_EQ(result.manifest->restart, RestartPolicy::kAlways);
  EXPECT_EQ(result.manifest->dependsOn, std::vector<std::string>{"fieldradio"});
}

TEST(Manifest, MissingFileIsAnIssue) {
  const auto result = loader().loadFile(GF_FIXTURES_DIR "/does-not-exist.toml");
  EXPECT_FALSE(result.ok());
  EXPECT_TRUE(hasIssue(result, "", "can't open"));
}

TEST(Manifest, TomlSyntaxErrorReportsLine) {
  const auto result = loader().loadString("[tool]\nid = \"x\nname = 1\n");
  ASSERT_FALSE(result.ok());
  ASSERT_EQ(result.issues.size(), 1U);
  EXPECT_NE(result.issues[0].message.find("line 2"), std::string::npos) << dump(result);
}

TEST(Manifest, SchemaRejectsBadToolFields) {
  struct Case {
    std::string tool;
    std::string path;
  };
  const Case cases[] = {
      {"[tool]\nname=\"x\"\nversion=\"1.0.0\"\nsdk_version=\"1\"\n", "/tool"},  // no id
      {"[tool]\nid=\"Bad_Id\"\nname=\"x\"\nversion=\"1.0.0\"\nsdk_version=\"1\"\n", "/tool/id"},
      {"[tool]\nid=\"ok\"\nname=\"x\"\nversion=\"1.0\"\nsdk_version=\"1\"\n", "/tool/version"},
      {"[tool]\nid=\"ok\"\nname=\"x\"\nversion=\"1.0.0\"\nsdk_version=\"2\"\n",
       "/tool/sdk_version"},
      {"[tool]\nid=\"ok\"\nname=\"x\"\nversion=\"1.0.0\"\nsdk_version=\"1\"\ncolour=\"red\"\n",
       "/tool"},
  };
  for (const auto& c : cases) {
    Parts parts;
    parts.tool = c.tool;
    const auto result = load(parts);
    EXPECT_FALSE(result.ok()) << c.tool;
    EXPECT_TRUE(hasIssue(result, c.path)) << c.tool << "\n" << dump(result);
  }
}

TEST(Manifest, SchemaRejectsUnknownTopLevelKey) {
  Parts parts;
  parts.extra = "\n[extras]\nx = 1\n";
  EXPECT_FALSE(load(parts).ok());
}

TEST(Manifest, SchemaRejectsBadRunFields) {
  const std::string head = "\n[run]\nplatforms = [\"linux-x86_64\"]\n";
  const std::string bad[] = {
      head + "entrypoint.linux-x86_64 = \"/usr/bin/tool\"\n",    // absolute
      head + "entrypoint.linux-x86_64 = \"../escape/tool\"\n",   // ..
      head + "entrypoint.linux-x86_64 = \"bin\\\\tool.exe\"\n",  // backslash
      head + "entrypoint.linux-x86_64 = \"bin/t\"\nstartup_timeout = \"15 seconds\"\n",
      head + "entrypoint.linux-x86_64 = \"bin/t\"\nrestart = \"sometimes\"\n",
      "\n[run]\nplatforms = [\"macos-arm64\"]\nentrypoint.macos-arm64 = \"bin/t\"\n",
      "\n[run]\nplatforms = []\nentrypoint.linux-x86_64 = \"bin/t\"\n",
  };
  for (const auto& run : bad) {
    Parts parts;
    parts.run = run;
    EXPECT_FALSE(load(parts).ok()) << run;
  }
}

TEST(Manifest, SchemaRejectsBadNtType) {
  Parts parts;
  parts.extra = "\n[[nt.publishes]]\ntopic = \"x\"\ntype = \"struct:\"\n";
  EXPECT_TRUE(hasIssue(load(parts), "/nt/publishes/0/type"));
  parts.extra = "\n[[nt.publishes]]\ntopic = \"x\"\ntype = \"long\"\n";
  EXPECT_TRUE(hasIssue(load(parts), "/nt/publishes/0/type"));
  parts.extra = "\n[[nt.publishes]]\ntopic = \"x\"\ntype = \"struct:Pose3d[]\"\n";
  EXPECT_TRUE(load(parts).ok());
}

TEST(Manifest, PlatformWithoutEntrypoint) {
  const auto result = loader().loadFile(GF_FIXTURES_DIR "/invalid-missing-entrypoint.toml");
  ASSERT_FALSE(result.ok());
  EXPECT_TRUE(hasIssue(result, "/run/entrypoint", "windows-x86_64")) << dump(result);
}

TEST(Manifest, EntrypointForUnlistedPlatform) {
  Parts parts;
  parts.run = R"(
[run]
platforms = ["linux-x86_64"]
entrypoint.linux-x86_64 = "bin/t"
entrypoint.windows-x86_64 = "bin/t.exe"
)";
  const auto result = load(parts);
  ASSERT_FALSE(result.ok());
  EXPECT_TRUE(hasIssue(result, "/run/entrypoint/windows-x86_64")) << dump(result);
}

TEST(Manifest, CantDependOnItself) {
  Parts parts;
  parts.extra = "\n[requires]\ndepends_on = [\"test-tool\"]\n";
  EXPECT_TRUE(hasIssue(load(parts), "/requires/depends_on/0", "itself"));
}

TEST(Manifest, DuplicatePublishedTopic) {
  Parts parts;
  parts.extra = R"(
[[nt.publishes]]
topic = "pose"
type = "struct:Pose2d"
[[nt.publishes]]
topic = "/GompeiField/test-tool/pose"
type = "struct:Pose2d"
)";
  EXPECT_TRUE(hasIssue(load(parts), "/nt/publishes/1/topic", "twice"));
}

TEST(Manifest, PublishOnlyInOwnNamespace) {
  Parts parts;
  parts.extra = "\n[[nt.publishes]]\ntopic = \"/SmartDashboard/x\"\ntype = \"double\"\n";
  EXPECT_TRUE(hasIssue(load(parts), "/nt/publishes/0/topic", "/GompeiField/test-tool/"));
  // Subscribing elsewhere is fine.
  parts.extra = "\n[[nt.subscribes]]\ntopic = \"/SmartDashboard/x\"\ntype = \"double\"\n";
  EXPECT_TRUE(load(parts).ok());
}

TEST(Manifest, DuplicateActionStreamAndPanelIds) {
  Parts parts;
  parts.extra = R"(
[[actions]]
id = "go"
label = "Go"
[[actions]]
id = "go"
label = "Go again"
[[streams]]
name = "cam"
kind = "video"
[[streams]]
name = "cam"
kind = "video"
[[ui.panels]]
id = "main"
label = "A"
widgets = [{ kind = "action", action = "go" }]
[[ui.panels]]
id = "main"
label = "B"
widgets = [{ kind = "action", action = "go" }]
)";
  const auto result = load(parts);
  EXPECT_TRUE(hasIssue(result, "/actions/1/id")) << dump(result);
  EXPECT_TRUE(hasIssue(result, "/streams/1/name")) << dump(result);
  EXPECT_TRUE(hasIssue(result, "/ui/panels/1/id")) << dump(result);
}

TEST(Manifest, CustomSchema) {
  const ManifestLoader permissive(R"({"$schema": "https://json-schema.org/draft/2020-12/schema",
    "type": "object"})");
  // Passes the schema but still gets the semantic checks.
  const auto result = permissive.loadString(Parts{}.toml());
  EXPECT_TRUE(result.ok()) << dump(result);
}

TEST(Manifest, InvalidCustomSchemaThrows) {
  EXPECT_THROW(ManifestLoader("{not json"), std::invalid_argument);
}

TEST(Manifest, DescribeListsEveryIssue) {
  const auto result = loader().loadFile(GF_FIXTURES_DIR "/invalid-missing-entrypoint.toml");
  const auto text = result.describe("broken.toml");
  EXPECT_NE(text.find("broken.toml: /run/entrypoint: "), std::string::npos) << text;
}

}  // namespace

namespace {

const char* const kPanelTool = R"(
[nt]
publishes = [
  { topic = "count", type = "int" },
  { topic = "ok", type = "boolean" },
  { topic = "name", type = "string" },
  { topic = "pose", type = "struct:Pose2d" },
  { topic = "poses", type = "struct:Pose3d[]" },
  { topic = "/GompeiField/test-tool/abs", type = "double" },
]
subscribes = [{ topic = "/GompeiField/hub/field/version", type = "int" }]

[[actions]]
id = "reset"
label = "Reset"
)";

TEST(Manifest, RejectsATimeoutTooLongToCount) {
  Parts parts;
  parts.run += "startup_timeout = \"99999999999999999999s\"\n";
  EXPECT_TRUE(hasIssue(load(parts), "/run/startup_timeout", "out of range"));
}

TEST(Manifest, KeepsDatesAndDecimalsInActionParams) {
  Parts parts;
  parts.extra =
      "[[actions]]\nid = \"go\"\nlabel = \"Go\"\n"
      "params = { default = { at = 2026-12-28T10:30:00Z, day = 2026-12-28, speed = 1.5 } }\n";
  const auto result = load(parts);
  ASSERT_TRUE(result.ok()) << dump(result);
  const auto& defaults = result.manifest->json["actions"][0]["params"]["default"];
  EXPECT_EQ(defaults["at"].as<std::string>(), "2026-12-28T10:30:00Z");
  EXPECT_EQ(defaults["day"].as<std::string>(), "2026-12-28");
  EXPECT_EQ(defaults["speed"].as<double>(), 1.5);
}

TEST(Manifest, RestartPolicyNamesMatchTheSchema) {
  using gompeifield::manifest::toString;
  EXPECT_EQ(toString(RestartPolicy::kOnFailure), "on-failure");
  EXPECT_EQ(toString(RestartPolicy::kAlways), "always");
  EXPECT_EQ(toString(RestartPolicy::kNever), "never");
}

TEST(Manifest, WidgetsShowOnlyTheTypesTheyCan) {
  const std::string types[] = {"int",           "double",          "float",
                               "boolean",       "string",          "struct:Pose2d",
                               "struct:Pose3d", "struct:Pose2d[]", "struct:Pose3d[]"};
  const std::pair<std::string, std::vector<bool>> kinds[] = {
      {"value", {true, true, true, true, true, false, false, false, false}},
      {"boolean", {false, false, false, true, false, false, false, false, false}},
      {"graph", {true, true, true, false, false, false, false, false, false}},
      {"field", {false, false, false, false, false, true, true, true, true}},
  };
  for (const auto& [kind, shows] : kinds) {
    for (std::size_t i = 0; i < std::size(types); ++i) {
      Parts parts;
      parts.extra = "[[nt.publishes]]\ntopic = \"x\"\ntype = \"" + types[i] +
                    "\"\n[[ui.panels]]\nid = \"main\"\nlabel = \"Main\"\n" +
                    "widgets = [{ kind = \"" + kind + "\", topic = \"x\" }]\n";
      EXPECT_EQ(load(parts).ok(), shows[i]) << kind << " " << types[i] << "\n" << dump(load(parts));
    }
  }
}

TEST(Manifest, APanelsActionMustExist) {
  Parts parts;
  parts.extra = R"(
[[ui.panels]]
id = "main"
label = "Main"
widgets = [{ kind = "action", action = "go" }]
)";
  EXPECT_TRUE(hasIssue(load(parts), "/ui/panels/0/widgets/0/action", "no action 'go'"));
}

TEST(Manifest, AnEmptyTopicIsTheToolsOwnFolder) {
  const auto result = load(Parts{});
  ASSERT_TRUE(result.ok()) << dump(result);
  EXPECT_EQ(resolveTopic(*result.manifest, {"", "int"}), "/GompeiField/test-tool/");
}

TEST(Manifest, SkipsPartsThatAreEmptyOrTheWrongShape) {
  const ManifestLoader permissive(R"({"$schema": "https://json-schema.org/draft/2020-12/schema",
    "type": "object"})");
  const auto result = permissive.loadString("requires = 1\n" + Parts{}.toml() + "[ui]\n");
  ASSERT_TRUE(result.ok()) << dump(result);
  EXPECT_TRUE(result.manifest->dependsOn.empty());
}

}  // namespace

TEST(Manifest, AcceptsDeclarativePanels) {
  Parts parts;
  parts.extra = std::string(kPanelTool) + R"(
[[ui.panels]]
id = "main"
label = "Main"
[[ui.panels.widgets]]
kind = "value"
topic = "count"
unit = "ticks"
[[ui.panels.widgets]]
kind = "value"
topic = "name"
[[ui.panels.widgets]]
kind = "boolean"
topic = "ok"
[[ui.panels.widgets]]
kind = "graph"
topic = "/GompeiField/test-tool/abs"
window_s = 10
width = 2
[[ui.panels.widgets]]
kind = "field"
topic = "pose"
[[ui.panels.widgets]]
kind = "field"
topic = "poses"
[[ui.panels.widgets]]
kind = "action"
action = "reset"
label = "Reset it"
)";
  const auto result = load(parts);
  EXPECT_TRUE(result.ok()) << dump(result);
}

TEST(Manifest, RejectsPanelWidgetsThatDontMatchTheTool) {
  Parts parts;
  parts.extra = std::string(kPanelTool) + R"(
[[ui.panels]]
id = "main"
label = "Main"
[[ui.panels.widgets]]
kind = "value"
topic = "missing"
[[ui.panels.widgets]]
kind = "graph"
topic = "name"
[[ui.panels.widgets]]
kind = "boolean"
topic = "count"
[[ui.panels.widgets]]
kind = "field"
topic = "count"
[[ui.panels.widgets]]
kind = "action"
action = "nope"
[[ui.panels.widgets]]
kind = "value"
topic = "/GompeiField/hub/field/version"
)";
  const auto result = load(parts);
  EXPECT_TRUE(hasIssue(result, "/ui/panels/0/widgets/0/topic")) << dump(result);
  EXPECT_TRUE(hasIssue(result, "/ui/panels/0/widgets/1/topic")) << dump(result);
  EXPECT_TRUE(hasIssue(result, "/ui/panels/0/widgets/2/topic")) << dump(result);
  EXPECT_TRUE(hasIssue(result, "/ui/panels/0/widgets/3/topic")) << dump(result);
  EXPECT_TRUE(hasIssue(result, "/ui/panels/0/widgets/4/action")) << dump(result);
  EXPECT_TRUE(hasIssue(result, "/ui/panels/0/widgets/5/topic"))
      << "panels show only the tool's own published topics\n"
      << dump(result);
}

TEST(Manifest, RejectsMalformedWidgets) {
  const std::vector<std::string> widgets = {
      R"w({ kind = "value" })w",                                      // no topic
      R"w({ kind = "action" })w",                                     // no action
      R"w({ kind = "action", action = "reset", topic = "count" })w",  // both
      R"w({ kind = "value", topic = "count", window_s = 5 })w",       // window_s is graph-only
      R"w({ kind = "boolean", topic = "ok", unit = "x" })w",          // unit is value/graph-only
      R"w({ kind = "video", topic = "count" })w",                     // not a kind (yet)
      R"w({ kind = "value", topic = "count", width = 5 })w",
      R"w({ kind = "value", topic = "count", script = "alert(1)" })w",
  };
  for (const auto& widget : widgets) {
    Parts parts;
    parts.extra = std::string(kPanelTool) + "\n[[ui.panels]]\nid = \"main\"\nlabel = \"Main\"\n" +
                  "widgets = [" + widget + "]\n";
    EXPECT_FALSE(load(parts).ok()) << widget;
  }
  Parts empty;
  empty.extra = std::string(kPanelTool) + "\n[[ui.panels]]\nid = \"main\"\nlabel = \"Main\"\n" +
                "widgets = []\n";
  EXPECT_FALSE(load(empty).ok()) << "a panel needs at least one widget";
}
