#pragma once

#include <filesystem>
#include <string>

namespace gompeifield::sdk {

enum class LogLevel { kDebug, kInfo, kWarn, kError };

const char* toString(LogLevel level);

// What the hub tells a tool through GOMPEIFIELD_* variables (docs/TOOL-SDK.md).
struct Environment {
  std::string hubUrl;           // GOMPEIFIELD_HUB_URL, http(s)://host:port
  std::filesystem::path hubCa;  // GOMPEIFIELD_HUB_CA; empty: system trust store
  std::string toolId;           // GOMPEIFIELD_TOOL_ID
  std::string token;            // GOMPEIFIELD_TOKEN
  std::string ntHost;           // GOMPEIFIELD_NT_SERVER, split
  unsigned int ntPort = 0;
  std::filesystem::path dataDir;        // GOMPEIFIELD_DATA_DIR
  LogLevel logLevel = LogLevel::kInfo;  // GOMPEIFIELD_LOG_LEVEL

  // Reads the process environment. Throws SdkError naming anything missing
  // or malformed.
  static Environment fromProcess();

  // ws(s)://host:port/api/v1/ws
  [[nodiscard]] std::string webSocketUrl() const;
};

}  // namespace gompeifield::sdk
