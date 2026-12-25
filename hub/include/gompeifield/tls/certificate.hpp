#pragma once

// The hub's TLS certificate (decision D2: HTTPS with a self-signed
// certificate per install, fingerprint pinning optional).
//
// On first start the hub makes an EC P-256 key and a self-signed certificate
// in <data-dir>/tls/, valid for kDefaultValidityDays, and keeps using them, so
// the fingerprint clients pin stays the same. It never overwrites files it
// finds there; an operator can also pass their own with --tls-cert/--tls-key.

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace gompeifield::tls {

inline constexpr int kDefaultValidityDays = 3650;

struct SubjectNames {
  std::vector<std::string> dns;
  std::vector<std::string> ips;  // IPv4 or IPv6 literals
};

// localhost, this host's name and <name>.local (mDNS), 127.0.0.1, ::1, and
// the bind address when it's a specific IP.
SubjectNames defaultSubjectNames(const std::string& bindAddress);

struct Pem {
  std::string certificate;
  std::string privateKey;
};

// Throws std::runtime_error if OpenSSL fails or a name is invalid.
Pem generateSelfSigned(const std::string& commonName, const SubjectNames& names,
                       int validityDays = kDefaultValidityDays);

// SHA-256 of the DER certificate as "AB:CD:...", the form browsers show.
// Empty if `certificatePem` doesn't parse.
std::string fingerprintSha256(std::string_view certificatePem);

struct Material {
  std::filesystem::path certificate;
  std::filesystem::path privateKey;
  std::string fingerprint;
  int daysLeft = 0;        // until notAfter; negative once expired
  bool generated = false;  // made just now
  std::string error;       // set on failure; the other fields are then unset

  [[nodiscard]] bool ok() const { return error.empty(); }
};

// Checks that both files parse and that the key belongs to the certificate.
Material loadExisting(const std::filesystem::path& certificate,
                      const std::filesystem::path& privateKey);

// Uses <dir>/cert.pem and <dir>/key.pem, making them if neither exists.
// If only one exists, or they don't match, it's an error: the hub won't
// replace a certificate someone may have pinned.
Material loadOrCreate(const std::filesystem::path& dir, const std::string& commonName,
                      const SubjectNames& names);

}  // namespace gompeifield::tls
