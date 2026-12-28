#include "gompeifield/sdk/environment.hpp"

#include <cstdlib>
#include <string>

#include "gompeifield/sdk/errors.hpp"

namespace gompeifield::sdk {

const char* toString(LogLevel level) {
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
  return "info";  // LCOV_EXCL_LINE: every level is above
}

namespace {

std::string get(const char* name, bool required) {
  const char* value = std::getenv(name);
  if (value == nullptr || *value == '\0') {
    if (required) {
      throw SdkError(std::string(name) +
                     " isn't set; tools are started by the hub (gompeifieldd), which sets it");
    }
    return {};
  }
  return value;
}

}  // namespace

Environment Environment::fromProcess() {
  Environment env;
  env.hubUrl = get("GOMPEIFIELD_HUB_URL", true);
  if (env.hubUrl.rfind("http://", 0) != 0 && env.hubUrl.rfind("https://", 0) != 0) {
    throw SdkError("GOMPEIFIELD_HUB_URL must start with http:// or https:// (got '" + env.hubUrl +
                   "')");
  }
  while (!env.hubUrl.empty() && env.hubUrl.back() == '/') {
    env.hubUrl.pop_back();
  }
  env.hubCa = get("GOMPEIFIELD_HUB_CA", false);
  env.toolId = get("GOMPEIFIELD_TOOL_ID", true);
  env.token = get("GOMPEIFIELD_TOKEN", true);
  env.dataDir = get("GOMPEIFIELD_DATA_DIR", true);

  const auto nt = get("GOMPEIFIELD_NT_SERVER", true);
  const auto colon = nt.rfind(':');
  std::string host = colon == std::string::npos ? "" : nt.substr(0, colon);
  if (host.size() >= 2 && host.front() == '[' && host.back() == ']') {
    host = host.substr(1, host.size() - 2);  // [::1]:5810
  }
  unsigned long port = 0;
  try {
    port = colon == std::string::npos ? 0 : std::stoul(nt.substr(colon + 1));
  } catch (const std::exception&) {
    port = 0;
  }
  if (host.empty() || port == 0 || port > 65535) {
    throw SdkError("GOMPEIFIELD_NT_SERVER must be host:port (got '" + nt + "')");
  }
  env.ntHost = host;
  env.ntPort = static_cast<unsigned int>(port);

  const auto level = get("GOMPEIFIELD_LOG_LEVEL", false);
  if (level == "debug") {
    env.logLevel = LogLevel::kDebug;
  } else if (level == "warn") {
    env.logLevel = LogLevel::kWarn;
  } else if (level == "error") {
    env.logLevel = LogLevel::kError;
  } else {
    env.logLevel = LogLevel::kInfo;
  }
  return env;
}

std::string Environment::webSocketUrl() const {
  if (hubUrl.rfind("https://", 0) == 0) {
    return "wss://" + hubUrl.substr(8) + "/api/v1/ws";
  }
  if (hubUrl.rfind("http://", 0) == 0) {
    return "ws://" + hubUrl.substr(7) + "/api/v1/ws";
  }
  return hubUrl + "/api/v1/ws";
}

}  // namespace gompeifield::sdk
