#pragma once

#include <stdexcept>
#include <string>

namespace gompeifield::sdk {

// A mistake in how the tool uses the SDK or in its environment: a missing
// GOMPEIFIELD_* variable, a topic or action that isn't in the manifest, a
// manifest that doesn't parse. Thrown before anything reaches the hub.
class SdkError : public std::runtime_error {
 public:
  explicit SdkError(const std::string& what) : std::runtime_error(what) {}
};

// Throw from an onConfigure handler when the tool can't run with that config.
// The tool exits with kExitConfigError (78) and the hub won't restart it
// until the config changes.
class ConfigError : public std::runtime_error {
 public:
  explicit ConfigError(const std::string& what) : std::runtime_error(what) {}
};

inline constexpr int kExitOk = 0;
inline constexpr int kExitFailure = 1;
inline constexpr int kExitConfigError = 78;  // EX_CONFIG

}  // namespace gompeifield::sdk
