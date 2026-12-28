#include "gompeifield/hub/log_store.hpp"

#include <gtest/gtest.h>

#include "gompeifield/util/files.hpp"
#include "temp_dir.hpp"

namespace gompeifield::hub {
namespace {

using gompeifield::testing::TempDir;
using std::chrono::seconds;

LogLine line(int t, LogLevel level, std::string message) {
  return {std::chrono::system_clock::time_point{seconds{t}}, level, std::move(message),
          jsoncons::json::null(), LogSource::kSdk};
}

LogQuery withLevel(LogLevel level) {
  LogQuery q;
  q.minLevel = level;
  return q;
}
LogQuery withLimit(std::size_t limit) {
  LogQuery q;
  q.limit = limit;
  return q;
}
LogQuery withSince(int t) {
  LogQuery q;
  q.since = std::chrono::system_clock::time_point{seconds{t}};
  return q;
}
LogStoreOptions options(std::size_t lines, std::uintmax_t bytes = 1U << 20U, int keep = 3) {
  LogStoreOptions o;
  o.memoryLines = lines;
  o.maxFileBytes = bytes;
  o.keepFiles = keep;
  return o;
}

TEST(LogStore, QueriesBySinceLevelAndLimit) {
  LogStore store({}, options(100));
  for (int i = 1; i <= 10; ++i) {
    store.append("t",
                 line(i, i % 2 == 0 ? LogLevel::kWarn : LogLevel::kInfo, "m" + std::to_string(i)));
  }
  EXPECT_EQ(store.query("t", {}).size(), 10U);
  EXPECT_TRUE(store.query("other", {}).empty());
  EXPECT_TRUE(store.query("t", withLimit(0)).empty());

  const auto warns = store.query("t", withLevel(LogLevel::kWarn));
  ASSERT_EQ(warns.size(), 5U);
  EXPECT_EQ(warns.front().message, "m2");

  const auto newest = store.query("t", withLimit(3));
  ASSERT_EQ(newest.size(), 3U);
  EXPECT_EQ(newest[0].message, "m8");
  EXPECT_EQ(newest[2].message, "m10");

  const auto since = store.query("t", withSince(7));
  ASSERT_EQ(since.size(), 3U);
  EXPECT_EQ(since[0].message, "m8");
}

TEST(LogStore, KeepsOnlyTheNewestInMemory) {
  LogStore store({}, options(3));
  for (int i = 1; i <= 5; ++i) {
    store.append("t", line(i, LogLevel::kInfo, std::to_string(i)));
  }
  const auto lines = store.query("t", {});
  ASSERT_EQ(lines.size(), 3U);
  EXPECT_EQ(lines[0].message, "3");
}

TEST(LogStore, WritesJsonLinesAndRotates) {
  TempDir tmp;
  LogStore store(tmp.path(), options(10, 200, 2));
  for (int i = 0; i < 20; ++i) {
    store.append(
        "t", line(i, LogLevel::kError, "a fairly long log message number " + std::to_string(i)));
  }
  const auto dir = tmp.path() / "t/logs";
  EXPECT_TRUE(std::filesystem::exists(dir / "tool.log"));
  EXPECT_TRUE(std::filesystem::exists(dir / "tool.log.1"));
  EXPECT_TRUE(std::filesystem::exists(dir / "tool.log.2"));
  EXPECT_FALSE(std::filesystem::exists(dir / "tool.log.3"));
  const auto text = util::readFile(dir / "tool.log");
  ASSERT_TRUE(text.has_value());
  const auto first = jsoncons::json::parse(text->substr(0, text->find('\n')));
  EXPECT_EQ(first["level"].as<std::string>(), "error");
  EXPECT_EQ(first["stream"].as<std::string>(), "sdk");
}

TEST(LogLevel, ParsesNames) {
  EXPECT_EQ(parseLogLevel("warn"), LogLevel::kWarn);
  EXPECT_FALSE(parseLogLevel("loud").has_value());
}

TEST(LogStore, KeepsLoggingInMemoryWhenItCantWriteFiles) {
  TempDir tmp;
  tmp.write("a-file", "x");
  LogStore store(tmp.path() / "a-file", options(10));
  store.append("t", line(1, LogLevel::kInfo, "still here"));
  ASSERT_EQ(store.query("t", {}).size(), 1U);
}

}  // namespace
}  // namespace gompeifield::hub
