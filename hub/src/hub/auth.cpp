#include "gompeifield/hub/auth.hpp"

#include "gompeifield/util/crypto.hpp"
#include "gompeifield/util/files.hpp"

namespace gompeifield::hub {

namespace {

std::string tokenHash(std::string_view token) { return util::toHex(util::sha256(token)); }

}  // namespace

jsoncons::json hashPassword(std::string_view password, std::uint32_t iterations) {
  const auto salt = util::randomBytes(16);
  const auto hash = util::pbkdf2Sha256(password, salt, iterations, 32);
  jsoncons::json record(jsoncons::json_object_arg);
  record["algorithm"] = "pbkdf2-sha256";
  record["iterations"] = iterations;
  record["salt"] = util::toHex(salt);
  record["hash"] = util::toHex(hash);
  return record;
}

bool verifyPassword(const jsoncons::json& record, std::string_view password) {
  try {
    if (record.at("algorithm").as<std::string>() != "pbkdf2-sha256") {
      return false;
    }
    const auto iterations = record.at("iterations").as<std::uint32_t>();
    std::vector<std::uint8_t> salt;
    if (iterations == 0 || !util::fromHex(record.at("salt").as<std::string>(), salt)) {
      return false;
    }
    const auto expected = record.at("hash").as<std::string>();
    const auto actual = util::toHex(util::pbkdf2Sha256(password, salt, iterations, 32));
    return util::constantTimeEquals(actual, expected);
  } catch (const std::exception&) {
    return false;
  }
}

bool writePasswordFile(const std::filesystem::path& file, std::string_view password,
                       std::uint32_t iterations, std::string* error) {
  std::string text;
  hashPassword(password, iterations).dump_pretty(text);
  text.push_back('\n');
  return util::writeFileAtomic(file, text, error, util::FileAccess::kOwnerOnly);
}

std::optional<jsoncons::json> readPasswordFile(const std::filesystem::path& file) {
  const auto text = util::readFile(file);
  if (!text) {
    return std::nullopt;
  }
  try {
    auto record = jsoncons::json::parse(*text);
    if (!record.is_object() || !record.contains("hash")) {
      return std::nullopt;
    }
    return record;
  } catch (const std::exception&) {
    return std::nullopt;
  }
}

SessionStore::SessionStore(std::chrono::seconds idleTimeout) : idleTimeout_(idleTimeout) {}

std::string SessionStore::create() {
  auto token = util::randomToken();
  const std::lock_guard<std::mutex> lock(mutex_);
  // Drop expired sessions so the map doesn't grow without bound.
  const auto now = Clock::now();
  for (auto it = lastUsed_.begin(); it != lastUsed_.end();) {
    it = now - it->second > idleTimeout_ ? lastUsed_.erase(it) : std::next(it);
  }
  lastUsed_[tokenHash(token)] = now;
  return token;
}

bool SessionStore::check(std::string_view token) {
  if (token.empty()) {
    return false;
  }
  const auto hash = tokenHash(token);
  const std::lock_guard<std::mutex> lock(mutex_);
  const auto it = lastUsed_.find(hash);
  if (it == lastUsed_.end()) {
    return false;
  }
  const auto now = Clock::now();
  if (now - it->second > idleTimeout_) {
    lastUsed_.erase(it);
    return false;
  }
  it->second = now;
  return true;
}

void SessionStore::revoke(std::string_view token) {
  const auto hash = tokenHash(token);
  const std::lock_guard<std::mutex> lock(mutex_);
  lastUsed_.erase(hash);
}

std::string ToolTokens::issue(const std::string& toolId) {
  auto token = util::randomToken();
  const std::lock_guard<std::mutex> lock(mutex_);
  for (auto it = byHash_.begin(); it != byHash_.end();) {
    it = it->second == toolId ? byHash_.erase(it) : std::next(it);
  }
  byHash_[tokenHash(token)] = toolId;
  return token;
}

std::optional<std::string> ToolTokens::toolFor(std::string_view token) const {
  if (token.empty()) {
    return std::nullopt;
  }
  const auto hash = tokenHash(token);
  const std::lock_guard<std::mutex> lock(mutex_);
  const auto it = byHash_.find(hash);
  if (it == byHash_.end()) {
    return std::nullopt;
  }
  return it->second;
}

void ToolTokens::revoke(const std::string& toolId) {
  const std::lock_guard<std::mutex> lock(mutex_);
  for (auto it = byHash_.begin(); it != byHash_.end();) {
    it = it->second == toolId ? byHash_.erase(it) : std::next(it);
  }
}

std::string sessionCookie(std::string_view header) {
  std::size_t pos = 0;
  while (pos < header.size()) {
    const auto end = header.find(';', pos);
    std::string_view part =
        header.substr(pos, end == std::string_view::npos ? std::string_view::npos : end - pos);
    while (!part.empty() && part.front() == ' ') {
      part.remove_prefix(1);
    }
    constexpr std::string_view kName = "gf_session=";
    if (part.substr(0, kName.size()) == kName) {
      return std::string(part.substr(kName.size()));
    }
    if (end == std::string_view::npos) {
      break;
    }
    pos = end + 1;
  }
  return {};
}

}  // namespace gompeifield::hub
