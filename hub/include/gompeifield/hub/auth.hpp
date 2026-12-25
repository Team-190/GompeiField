#pragma once

// Decision D5: reads are open; writes need a dashboard session (field
// password) or, on the tool channel, the tool's per-launch token.
//
// The password is stored as PBKDF2-HMAC-SHA256 in <data-dir>/auth.json. With
// no password set, nobody can log in, so the hub is read-only until an
// operator runs `gompeifieldd set-password`.

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <jsoncons/json.hpp>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace gompeifield::hub {

inline constexpr std::uint32_t kDefaultPasswordIterations = 210'000;

// {"algorithm":"pbkdf2-sha256","iterations":N,"salt":hex,"hash":hex}
jsoncons::json hashPassword(std::string_view password,
                            std::uint32_t iterations = kDefaultPasswordIterations);
bool verifyPassword(const jsoncons::json& record, std::string_view password);

bool writePasswordFile(const std::filesystem::path& file, std::string_view password,
                       std::uint32_t iterations, std::string* error);
// nullopt if there's no usable password file.
std::optional<jsoncons::json> readPasswordFile(const std::filesystem::path& file);

// Dashboard sessions: random tokens kept only as their SHA-256, with an idle
// timeout. Lost on hub restart (users log in again).
class SessionStore {
 public:
  using Clock = std::chrono::steady_clock;
  explicit SessionStore(std::chrono::seconds idleTimeout = std::chrono::hours(12));

  std::string create();
  // True and refreshes the session if the token is live.
  bool check(std::string_view token);
  void revoke(std::string_view token);

 private:
  std::chrono::seconds idleTimeout_;
  std::mutex mutex_;
  std::map<std::string, Clock::time_point> lastUsed_;  // sha256(token) -> last use
};

// Per-launch tool tokens. Issued at spawn, revoked when the process exits.
class ToolTokens {
 public:
  std::string issue(const std::string& toolId);
  [[nodiscard]] std::optional<std::string> toolFor(std::string_view token) const;
  void revoke(const std::string& toolId);

 private:
  mutable std::mutex mutex_;
  std::map<std::string, std::string> byHash_;  // sha256(token) -> tool id
};

// Reads the gf_session value from a Cookie header ("" if absent).
std::string sessionCookie(std::string_view cookieHeader);

}  // namespace gompeifield::hub
