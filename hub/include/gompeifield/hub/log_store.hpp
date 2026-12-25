#pragma once

// Per-tool log lines: the last N in memory (for GET /logs and the dashboard)
// and an append-only file per tool, rotated by size
// (<data-dir>/tools/<id>/logs/tool.log, tool.log.1, ...).
//
// Lines come from the SDK's `log` messages and from the tool's stdout
// (level info) and stderr (level warn).

#include <chrono>
#include <cstddef>
#include <deque>
#include <filesystem>
#include <fstream>
#include <jsoncons/json.hpp>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gompeifield::hub {

enum class LogLevel { kDebug, kInfo, kWarn, kError };
std::string_view toString(LogLevel level);
std::optional<LogLevel> parseLogLevel(std::string_view text);

enum class LogSource { kSdk, kStdout, kStderr, kHub };
std::string_view toString(LogSource source);

struct LogLine {
  std::chrono::system_clock::time_point time;
  LogLevel level = LogLevel::kInfo;
  std::string message;
  jsoncons::json fields;  // object, or null
  LogSource source = LogSource::kSdk;

  [[nodiscard]] jsoncons::json toJson() const;  // OpenAPI LogLine
};

struct LogQuery {
  std::optional<std::chrono::system_clock::time_point> since;  // strictly after
  LogLevel minLevel = LogLevel::kDebug;
  std::size_t limit = 500;  // the newest `limit` matches, oldest first
};

struct LogStoreOptions {
  std::size_t memoryLines = 5000;
  std::uintmax_t maxFileBytes = 5U * 1024U * 1024U;
  int keepFiles = 3;  // rotated files kept besides the current one
};

class LogStore {
 public:
  // `logsRoot` is <data-dir>/tools; files go in <logsRoot>/<id>/logs/.
  // An empty path keeps logs in memory only.
  explicit LogStore(std::filesystem::path logsRoot, LogStoreOptions options = {});

  void append(const std::string& toolId, LogLine line);
  [[nodiscard]] std::vector<LogLine> query(const std::string& toolId, const LogQuery& query) const;

 private:
  struct ToolLogs {
    std::deque<LogLine> lines;
    std::ofstream file;
    std::uintmax_t fileBytes = 0;
  };
  void writeToFile(const std::string& toolId, ToolLogs& logs, const LogLine& line);

  std::filesystem::path root_;
  LogStoreOptions options_;
  mutable std::mutex mutex_;
  std::map<std::string, ToolLogs> tools_;
};

}  // namespace gompeifield::hub
