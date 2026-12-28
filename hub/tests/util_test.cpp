#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>

#include "faults.hpp"
#include "gompeifield/util/files.hpp"
#include "gompeifield/util/json_schema.hpp"
#include "gompeifield/util/time.hpp"
#include "temp_dir.hpp"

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
  EXPECT_EQ(parseRfc3339("2026-12-24t18:04:05.123z"), expected);
  EXPECT_EQ(parseRfc3339("2026-12-24 18:04:05.123Z"), expected);
  EXPECT_EQ(parseRfc3339("0000-01-01T00:00:00Z"), parseRfc3339("0000-01-01T00:00:00+00:00"));
#ifndef _WIN32
  // Further than the clock reaches. (On Windows it reaches every year.)
  EXPECT_FALSE(parseRfc3339("1677-01-01T00:00:00Z"));
  EXPECT_FALSE(parseRfc3339("2263-01-01T00:00:00Z"));
  EXPECT_TRUE(parseRfc3339("1678-01-01T00:00:00Z"));
  EXPECT_TRUE(parseRfc3339("2262-01-01T00:00:00Z"));
#endif
  const char* const kBad[] = {
      "", "2026-12-24", "2026-12-24T18:04:05", "yesterday",
      // Each part, not a number.
      "x026-12-24T18:04:05Z", "2026-x2-24T18:04:05Z", "2026-12-x4T18:04:05Z",
      "2026-12-24Tx8:04:05Z", "2026-12-24T18:x4:05Z", "2026-12-24T18:04:x5Z",
      "2026-12-24T18:04:/5Z",
      // Each separator, wrong.
      "2026/12-24T18:04:05Z", "2026-12/24T18:04:05Z", "2026-12-24_18:04:05Z",
      "2026-12-24T18.04:05Z", "2026-12-24T18:04.05Z",
      // Each part, out of range.
      "2026-00-01T00:00:00Z", "2026-13-01T00:00:00Z", "2026-12-00T00:00:00Z",
      "2026-12-32T00:00:00Z", "2026-12-24T24:00:00Z", "2026-12-24T00:60:00Z",
      "2026-12-24T00:00:61Z",
      // Fractions and time zones.
      "2026-12-24T18:04:05.Z", "2026-12-24T18:04:05.1", "2026-12-24T18:04:05.1/",
      "2026-12-24T18:04:05Zjunk", "2026-12-24T18:04:05 UTC", "2026-12-24T18:04:05+x1:00",
      "2026-12-24T18:04:05+01", "2026-12-24T18:04:05+01.00", "2026-12-24T18:04:05+01:x0",
      "2026-12-24T18:04:05+25:00", "2026-12-24T18:04:05+01:60"};
  for (const char* bad : kBad) {
    EXPECT_FALSE(parseRfc3339(bad).has_value()) << bad;
  }
}

TEST(Files, AtomicWriteSaysWhatWentWrong) {
  gompeifield::testing::TempDir tmp;
  std::string error;
  tmp.write("a-file", "x");
  EXPECT_FALSE(writeFileAtomic(tmp.path() / "a-file" / "config.json", "x", &error));
  EXPECT_NE(error.find("can't create"), std::string::npos) << error;

  tmp.write("a-folder/inside", "x");
  EXPECT_FALSE(writeFileAtomic(tmp.path() / "a-folder", "x", &error));
  EXPECT_NE(error.find("can't replace"), std::string::npos) << error;
  EXPECT_FALSE(writeFileAtomic(tmp.path() / "a-folder", "x"));  // the message is optional

  // The name fits, but not with the temporary file's suffix.
  const auto tooLong = tmp.path() / std::string(250, 'n');
  EXPECT_FALSE(writeFileAtomic(tooLong, "x", &error));
  EXPECT_NE(error.find("can't write"), std::string::npos) << error;
  EXPECT_FALSE(writeFileAtomic(tooLong, "x", &error, FileAccess::kOwnerOnly));
  EXPECT_NE(error.find("can't restrict"), std::string::npos) << error;

#ifndef _WIN32
  tmp.write("disk/config.json", "old");
  {
    const gompeifield::testing::FullDisk full;
    EXPECT_FALSE(writeFileAtomic(tmp.path() / "disk/config.json", "new", &error));
  }
  EXPECT_NE(error.find("write failed"), std::string::npos) << error;
  EXPECT_EQ(readFile(tmp.path() / "disk/config.json"), "old");
  const auto entries = std::filesystem::directory_iterator(tmp.path() / "disk");
  EXPECT_EQ(std::distance(begin(entries), end(entries)), 1);  // no temporary file left
#endif
}

}  // namespace
}  // namespace gompeifield::util
