#include "gompeifield/hub/registry.hpp"

#include <gtest/gtest.h>

#include "gompeifield/platform/process.hpp"
#include "temp_dir.hpp"

namespace gompeifield::hub {
namespace {

using gompeifield::testing::TempDir;

std::string manifestFor(std::string_view id, std::string_view extra = "") {
  return "[tool]\nid = \"" + std::string(id) +
         "\"\nname = \"T\"\nversion = \"1.0.0\"\nsdk_version = \"1\"\n"
         "[run]\nplatforms = [\"linux-x86_64\", \"windows-x86_64\"]\n"
         "entrypoint.linux-x86_64 = \"bin/t\"\nentrypoint.windows-x86_64 = \"bin/t.exe\"\n"
         "[config]\nschema = \"config.schema.json\"\ndefault = \"config.default.json\"\n" +
         std::string(extra);
}

constexpr std::string_view kSchema =
    R"({"type":"object","properties":{"rate":{"type":"integer","minimum":1}},"additionalProperties":false})";

void writeTool(const TempDir& tmp, std::string_view dir, std::string_view id,
               std::string_view defaults = R"({"rate": 5})", std::string_view extra = "") {
  tmp.write(std::filesystem::path(dir) / "gompeifield-tool.toml", manifestFor(id, extra));
  tmp.write(std::filesystem::path(dir) / "config.schema.json", kSchema);
  tmp.write(std::filesystem::path(dir) / "config.default.json", defaults);
}

const manifest::ManifestLoader& loader() {
  static const manifest::ManifestLoader instance;
  return instance;
}

TEST(Registry, LoadsValidToolsSortedById) {
  TempDir tmp;
  writeTool(tmp, "zeta", "zeta");
  writeTool(tmp, "alpha", "alpha", R"({"rate": 2})",
            "[[actions]]\nid = \"go\"\nlabel = \"Go\"\n"
            "params = { type = \"object\", required = [\"n\"] }\n");
  tmp.write("not-a-tool/readme.txt", "ignored");

  const auto result = scanTools(tmp.path(), loader(), "linux-x86_64");
  EXPECT_TRUE(result.errors.empty()) << result.errors[0];
  ASSERT_EQ(result.tools.size(), 2U);
  const auto& alpha = result.tools[0];
  EXPECT_EQ(alpha.manifest.id, "alpha");
  EXPECT_EQ(alpha.defaultConfig["rate"].as<int>(), 2);
  EXPECT_EQ(alpha.executable,
            (std::filesystem::absolute(tmp.path()) / "alpha/bin/t").lexically_normal());
  EXPECT_EQ(alpha.manifestSha256.size(), 64U);
  ASSERT_EQ(alpha.actionParams.count("go"), 1U);
  EXPECT_FALSE(alpha.actionParams.at("go").accepts(jsoncons::json::parse("{}")));
  EXPECT_TRUE(alpha.actionParams.at("go").accepts(jsoncons::json::parse(R"({"n": 1})")));
  EXPECT_EQ(result.tools[1].manifest.id, "zeta");

  const auto windows = scanTools(tmp.path(), loader(), "windows-x86_64");
  ASSERT_EQ(windows.tools.size(), 2U);
  EXPECT_EQ(windows.tools[0].executable.filename(), "t.exe");
}

TEST(Registry, SkipsBrokenToolsAndKeepsTheRest) {
  TempDir tmp;
  writeTool(tmp, "good", "good");
  writeTool(tmp, "bad-default", "bad-default", R"({"rate": 0})");
  writeTool(tmp, "dup", "good");
  tmp.write("bad-manifest/gompeifield-tool.toml", "[tool]\nid = \"Bad Id\"\n");
  tmp.write("no-schema/gompeifield-tool.toml", manifestFor("no-schema"));
  tmp.write("no-schema/config.default.json", "{}");

  const auto result = scanTools(tmp.path(), loader(), "linux-x86_64");
  ASSERT_EQ(result.tools.size(), 1U);
  EXPECT_EQ(result.tools[0].manifest.id, "good");
  ASSERT_EQ(result.errors.size(), 4U);
  std::string all;
  for (const auto& e : result.errors) {
    all += e + "\n";
  }
  EXPECT_NE(all.find("config.default doesn't pass config.schema: /rate"), std::string::npos) << all;
  EXPECT_NE(all.find("already used by"), std::string::npos) << all;
  EXPECT_NE(all.find("config.schema: can't read"), std::string::npos) << all;
  EXPECT_NE(all.find("bad-manifest"), std::string::npos) << all;
}

TEST(Registry, SaysWhichFileOrSchemaIsBroken) {
  TempDir tmp;
  constexpr std::string_view kNoSuchRef = R"({"$ref": "#/$defs/missing"})";
  writeTool(tmp, "bad-json", "bad-json", "{not json");
  writeTool(tmp, "bad-schema", "bad-schema");
  tmp.write("bad-schema/config.schema.json", kNoSuchRef);
  writeTool(tmp, "bad-params", "bad-params", "{}",
            "[[actions]]\nid = \"go\"\nlabel = \"Go\"\n"
            "params = { \"$ref\" = \"#/$defs/missing\" }\n");
  const std::pair<const char*, const char*> cases[] = {
      {"bad-json", "isn't valid JSON"},
      {"bad-schema", "config.schema: "},
      {"bad-params", "actions.go.params: "},
      {"no-manifest", "can't read file"},
  };
  for (const auto& [dir, expected] : cases) {
    std::vector<std::string> errors;
    EXPECT_FALSE(loadTool(tmp.path() / dir, loader(), "linux-x86_64", errors)) << dir;
    ASSERT_EQ(errors.size(), 1U) << dir;
    EXPECT_NE(errors[0].find(expected), std::string::npos) << errors[0];
  }
}

TEST(Registry, RejectsUnsupportedPlatformAndMissingDir) {
  TempDir tmp;
  writeTool(tmp, "tee", "tee");
  const auto result = scanTools(tmp.path(), loader(), "linux-aarch64");
  EXPECT_TRUE(result.tools.empty());
  ASSERT_EQ(result.errors.size(), 1U);
  EXPECT_NE(result.errors[0].find("doesn't support linux-aarch64"), std::string::npos)
      << result.errors[0];

  const auto missing = scanTools(tmp.path() / "nope", loader(), "linux-x86_64");
  ASSERT_EQ(missing.errors.size(), 1U);
}

TEST(Registry, LoadsTheRepoHelloField) {
  std::vector<std::string> errors;
  const auto tool = loadTool(std::filesystem::path(GF_SOURCE_DIR) / "tools/hellofield", loader(),
                             platform::platformName(), errors);
  ASSERT_TRUE(tool.has_value()) << errors[0];
  EXPECT_EQ(tool->manifest.id, "hellofield");
  EXPECT_EQ(tool->actionParams.count("reset-counter"), 1U);
}

TEST(Registry, ScansSeveralToolsDirsAndKeepsTheFirstOfADuplicateId) {
  TempDir tmp;
  writeTool(tmp, "packaged/hello", "hello");
  writeTool(tmp, "packaged/alpha", "alpha");
  writeTool(tmp, "local/mine", "mine");
  writeTool(tmp, "local/hello-copy", "hello");

  const auto result =
      scanTools(std::vector<std::filesystem::path>{tmp.path() / "packaged", tmp.path() / "local",
                                                   tmp.path() / "missing"},
                loader(), "linux-x86_64");
  ASSERT_EQ(result.tools.size(), 3U);
  EXPECT_EQ(result.tools[0].manifest.id, "alpha");
  EXPECT_EQ(result.tools[1].manifest.id, "hello");
  EXPECT_EQ(result.tools[1].dir.parent_path().filename(), "packaged");
  EXPECT_EQ(result.tools[2].manifest.id, "mine");
  ASSERT_EQ(result.errors.size(), 2U);
  EXPECT_NE(result.errors[0].find("missing: not a directory"), std::string::npos)
      << result.errors[0];
  EXPECT_NE(result.errors[1].find("tool id 'hello' is already used"), std::string::npos)
      << result.errors[1];
}

}  // namespace
}  // namespace gompeifield::hub
