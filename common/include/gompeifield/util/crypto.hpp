#pragma once

// Small, dependency-free crypto helpers for the hub: SHA-256 (manifest hashes),
// HMAC-SHA-256 and PBKDF2-HMAC-SHA-256 (field password, D5), random tokens and
// constant-time comparison. Not a general crypto library.

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gompeifield::util {

using Sha256Digest = std::array<std::uint8_t, 32>;

class Sha256 {
 public:
  Sha256();
  void update(std::span<const std::uint8_t> data);
  void update(std::string_view data);
  Sha256Digest finish();

 private:
  void compress(const std::uint8_t* block);

  std::array<std::uint32_t, 8> state_{};
  std::array<std::uint8_t, 64> buffer_{};
  std::size_t bufferLen_ = 0;
  std::uint64_t totalBytes_ = 0;
};

Sha256Digest sha256(std::string_view data);
Sha256Digest hmacSha256(std::span<const std::uint8_t> key, std::span<const std::uint8_t> message);
std::vector<std::uint8_t> pbkdf2Sha256(std::string_view password,
                                       std::span<const std::uint8_t> salt, std::uint32_t iterations,
                                       std::size_t length);

std::string toHex(std::span<const std::uint8_t> bytes);
// Returns false (and leaves `out` unspecified) if `hex` isn't valid hex.
bool fromHex(std::string_view hex, std::vector<std::uint8_t>& out);

// Cryptographically random bytes from the OS (std::random_device).
std::vector<std::uint8_t> randomBytes(std::size_t count);
// A random token: `bytes` random bytes as lowercase hex.
std::string randomToken(std::size_t bytes = 32);

// Compares without an early exit, so timing doesn't reveal the match length.
bool constantTimeEquals(std::string_view a, std::string_view b);

}  // namespace gompeifield::util
