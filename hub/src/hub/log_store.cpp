#include "gompeifield/hub/log_store.hpp"

#include <system_error>

#include "gompeifield/util/time.hpp"

namespace gompeifield::hub {

namespace fs = std::filesystem;

std::string_view toString(LogLevel level) {
  switch (level) {
    case LogLevel::kDebug:
      return "debug";
    case LogLevel::kInfo:
      return "info";
    case LogLevel::kWarn:
      return "warn";
    case LogLevel::kError:
      return "error";
  }
  return "info";  // LCOV_EXCL_LINE: every level is handled above
}

std::optional<LogLevel> parseLogLevel(std::string_view text) {
  for (const auto level : {LogLevel::kDebug, LogLevel::kInfo, LogLevel::kWarn, LogLevel::kError}) {
    if (toString(level) == text) {
      return level;
    }
  }
  return std::nullopt;
}

std::string_view toString(LogSource source) {
  switch (source) {
    case LogSource::kSdk:
      return "sdk";
    case LogSource::kStdout:
      return "stdout";
    case LogSource::kStderr:
      return "stderr";
    case LogSource::kHub:
      return "hub";
  }
  return "sdk";  // LCOV_EXCL_LINE: every source is handled above
}

jsoncons::json LogLine::toJson() const {
  jsoncons::json out(jsoncons::json_object_arg);
  out["time"] = util::formatRfc3339(time);
  out["level"] = std::string(toString(level));
  out["message"] = message;
  if (fields.is_object()) {
    out["fields"] = fields;
  }
  out["stream"] = std::string(toString(source));
  return out;
}

LogStore::LogStore(fs::path logsRoot, LogStoreOptions options)
    : root_(std::move(logsRoot)), options_(options) {}

void LogStore::writeToFile(const std::string& toolId, ToolLogs& logs, const LogLine& line) {
  if (root_.empty()) {
    return;
  }
  const fs::path dir = root_ / toolId / "logs";
  const fs::path current = dir / "tool.log";
  std::error_code ec;
  if (!logs.file.is_open()) {
    fs::create_directories(dir, ec);
    logs.file.open(current, std::ios::app | std::ios::binary);
    logs.fileBytes = fs::exists(current, ec) ? fs::file_size(current, ec) : 0;
  }
  if (logs.fileBytes >= options_.maxFileBytes) {
    logs.file.close();
    for (int i = options_.keepFiles; i >= 1; --i) {
      fs::path from = current;
      if (i > 1) {
        from += "." + std::to_string(i - 1);
      }
      fs::path to = current;
      to += "." + std::to_string(i);
      fs::remove(to, ec);
      fs::rename(from, to, ec);
    }
    logs.file.open(current, std::ios::trunc | std::ios::binary);
    logs.fileBytes = 0;
  }
  if (!logs.file) {
    return;
  }
  // One JSON object per line, the same shape the API returns.
  std::string text;
  line.toJson().dump(text);
  text.push_back('\n');
  logs.file << text;
  logs.file.flush();
  logs.fileBytes += text.size();
}

void LogStore::append(const std::string& toolId, LogLine line) {
  const std::lock_guard<std::mutex> lock(mutex_);
  ToolLogs& logs = tools_[toolId];
  writeToFile(toolId, logs, line);
  logs.lines.push_back(std::move(line));
  while (logs.lines.size() > options_.memoryLines) {
    logs.lines.pop_front();
  }
}

std::vector<LogLine> LogStore::query(const std::string& toolId, const LogQuery& query) const {
  const std::lock_guard<std::mutex> lock(mutex_);
  std::vector<LogLine> out;
  const auto it = tools_.find(toolId);
  if (it == tools_.end() || query.limit == 0) {
    return out;
  }
  // Walk newest to oldest so `limit` keeps the newest matches.
  for (auto line = it->second.lines.rbegin(); line != it->second.lines.rend(); ++line) {
    if (query.since && line->time <= *query.since) {
      break;  // lines are appended in time order
    }
    if (line->level < query.minLevel) {
      continue;
    }
    out.push_back(*line);
    if (out.size() == query.limit) {
      break;
    }
  }
  std::reverse(out.begin(), out.end());
  return out;
}

}  // namespace gompeifield::hub
