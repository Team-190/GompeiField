#include "gompeifield/hub/config_store.hpp"

#include <gtest/gtest.h>

#include "gompeifield/util/files.hpp"
#include "temp_dir.hpp"

namespace gompeifield::hub {
namespace {

using gompeifield::testing::TempDir;
using jsoncons::json;

util::JsonSchema schema() {
  return util::JsonSchema::parse(
      R"({"type":"object","properties":{"rate":{"type":"integer","minimum":1}},"required":["rate"]})");
}

TEST(ToolConfigStore, StartsWithDefaultsAndPersistsPuts) {
  TempDir tmp;
  const auto file = tmp.path() / "tools/t/config.json";
  {
    ToolConfigStore store(file, schema(), json::parse(R"({"rate": 5})"));
    EXPECT_EQ(store.load(), "");
    EXPECT_EQ(store.current().version, 1);
    EXPECT_EQ(store.current().config["rate"].as<int>(), 5);

    const auto ok = store.put(json::parse(R"({"rate": 7})"), 1);
    EXPECT_EQ(ok.status, PutStatus::kOk);
    EXPECT_EQ(store.current().version, 2);

    const auto stale = store.put(json::parse(R"({"rate": 8})"), 1);
    EXPECT_EQ(stale.status, PutStatus::kStale);

    const auto invalid = store.put(json::parse(R"({"rate": 0})"), std::nullopt);
    EXPECT_EQ(invalid.status, PutStatus::kInvalid);
    ASSERT_EQ(invalid.issues.size(), 1U);
    EXPECT_EQ(invalid.issues[0].path, "/rate");
    EXPECT_EQ(store.current().version, 2);
  }
  ToolConfigStore reopened(file, schema(), json::parse(R"({"rate": 5})"));
  EXPECT_EQ(reopened.load(), "");
  EXPECT_EQ(reopened.current().version, 2);
  EXPECT_EQ(reopened.current().config["rate"].as<int>(), 7);
}

TEST(ToolConfigStore, SetsAsideAStoredConfigThatNoLongerValidates) {
  TempDir tmp;
  const auto file = tmp.path() / "config.json";
  tmp.write("config.json", R"({"version": 4, "config": {"rate": "fast"}})");
  ToolConfigStore store(file, schema(), json::parse(R"({"rate": 5})"));
  const auto warning = store.load();
  EXPECT_NE(warning.find("no longer passes"), std::string::npos) << warning;
  EXPECT_EQ(store.current().version, 5);
  EXPECT_EQ(store.current().config["rate"].as<int>(), 5);
  EXPECT_TRUE(std::filesystem::exists(tmp.path() / "config.json.invalid"));

  tmp.write("garbage/config.json", "{not json");
  ToolConfigStore garbage(tmp.path() / "garbage/config.json", schema(),
                          json::parse(R"({"rate": 1})"));
  EXPECT_NE(garbage.load().find("can't parse"), std::string::npos);
  EXPECT_EQ(garbage.current().version, 1);
}

TEST(FieldConfigStore, DefaultIsValidAndVersionMustIncrement) {
  TempDir tmp;
  FieldConfigStore store(tmp.path() / "field.json");
  EXPECT_EQ(store.load(), "");
  EXPECT_EQ(store.version(), 1);

  auto next = store.current();
  next["version"] = 3;
  EXPECT_EQ(store.put(next).status, PutStatus::kStale);
  next["version"] = 2;
  EXPECT_EQ(store.put(next).status, PutStatus::kOk);
  EXPECT_EQ(store.version(), 2);

  auto bad = store.current();
  bad["version"] = 3;
  bad["field"]["season"] = 1900;
  const auto invalid = store.put(bad);
  EXPECT_EQ(invalid.status, PutStatus::kInvalid);
  EXPECT_EQ(invalid.issues.at(0).path, "/field/season");

  FieldConfigStore reopened(tmp.path() / "field.json");
  EXPECT_EQ(reopened.load(), "");
  EXPECT_EQ(reopened.version(), 2);
}

TEST(FieldConfigStore, AcceptsTheRepoExample) {
  TempDir tmp;
  FieldConfigStore store(tmp.path() / "field.json");
  const auto example = util::readFile(std::filesystem::path(GF_SOURCE_DIR) /
                                      "schemas/examples/field-config.example.json");
  ASSERT_TRUE(example.has_value());
  auto doc = json::parse(*example);
  doc["version"] = 2;
  const auto result = store.put(doc);
  EXPECT_EQ(result.status, PutStatus::kOk)
      << (result.issues.empty() ? result.error : result.issues[0].message);
}

}  // namespace
}  // namespace gompeifield::hub
