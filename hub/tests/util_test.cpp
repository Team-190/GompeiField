#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>

#include "gompeifield/util/files.hpp"
#include "gompeifield/util/json_schema.hpp"
#include "gompeifield/util/time.hpp"

namespace gompeifield::util {
namespace {

TEST(Time, FormatsRfc3339Utc) {
  using namespace std::chrono;
  const system_clock::time_point t{milliseconds{1798135445123}};  // 2026-12-24T18:04:05.123Z
  EXPECT_EQ(formatRfc3339(t), "2026-12-24T18:04:05.123Z");
  EXPECT_EQ(formatRfc3339(system_clock::time_point{}), "1970-01-01T00:00:00.000Z");
  EXPECT_EQ(nowRfc3339().size(), 24U);
}

TEST(Files, AtomicWriteCreatesAndReplaces) {
  const auto dir =
      std::filesystem::temp_directory_path() /
      ("gf-files-" + std::to_string(::testing::UnitTest::GetInstance()->random_seed()));
  std::filesystem::remove_all(dir);
  const auto path = dir / "nested" / "config.json";
  std::string error;
  ASSERT_TRUE(writeFileAtomic(path, "{\"a\":1}", &error)) << error;
  EXPECT_EQ(readFile(path), "{\"a\":1}");
  ASSERT_TRUE(writeFileAtomic(path, "second", &error)) << error;
  EXPECT_EQ(readFile(path), "second");
  // No temp files left behind.
  std::size_t count = 0;
  for ([[maybe_unused]] const auto& entry :
       std::filesystem::directory_iterator(path.parent_path())) {
    ++count;
  }
  EXPECT_EQ(count, 1U);
  EXPECT_FALSE(readFile(dir / "missing").has_value());
  std::filesystem::remove_all(dir);
}

TEST(JsonSchema, ValidatesAndReportsPaths) {
  const auto schema = JsonSchema::parse(R"({
    "$schema": "https://json-schema.org/draft/2020-12/schema",
    "type": "object",
    "properties": {"fps": {"type": "integer", "minimum": 1}},
    "required": ["fps"],
    "additionalProperties": false
  })");
  EXPECT_TRUE(schema.accepts(jsoncons::json::parse(R"({"fps": 30})")));
  const auto issues = schema.validate(jsoncons::json::parse(R"({"fps": 0})"));
  ASSERT_EQ(issues.size(), 1U);
  EXPECT_EQ(issues[0].path, "/fps");
  EXPECT_FALSE(schema.accepts(jsoncons::json::parse(R"({})")));
  EXPECT_FALSE(schema.accepts(jsoncons::json::parse(R"({"fps": 1, "x": 2})")));
}

TEST(JsonSchema, RejectsBadSchema) {
  EXPECT_THROW(JsonSchema::parse("not json"), std::invalid_argument);
  // jsoncons compiles schemas leniently (it does not check them against the
  // metaschema; CI does that with check-jsonschema), but it rejects a $ref it
  // cannot resolve.
  EXPECT_THROW(JsonSchema::parse(R"({"$ref": "#/$defs/missing"})"), std::invalid_argument);
}

}  // namespace
}  // namespace gompeifield::util

namespace gompeifield::util {
namespace {

TEST(Time, ParsesRfc3339) {
  using namespace std::chrono;
  const auto expected = system_clock::time_point{milliseconds{1798135445123}};
  EXPECT_EQ(parseRfc3339("2026-12-24T18:04:05.123Z"), expected);
  EXPECT_EQ(parseRfc3339("2026-12-24T19:04:05.123+01:00"), expected);
  EXPECT_EQ(parseRfc3339("2026-12-24T13:04:05.123-05:00"), expected);
  EXPECT_EQ(parseRfc3339(formatRfc3339(expected)), expected);
  EXPECT_EQ(parseRfc3339("1970-01-01T00:00:00Z"), system_clock::time_point{});
  for (const char* bad : {"", "2026-12-24", "2026-12-24T18:04:05", "2026-13-01T00:00:00Z",
                          "2026-12-24T18:04:05.Z", "2026-12-24T18:04:05Zjunk", "yesterday"}) {
    EXPECT_FALSE(parseRfc3339(bad).has_value()) << bad;
  }
}

}  // namespace
}  // namespace gompeifield::util
