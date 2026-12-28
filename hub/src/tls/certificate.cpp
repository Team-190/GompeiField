#include "gompeifield/tls/certificate.hpp"

#include <openssl/bio.h>
#include <openssl/bn.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <cctype>
#include <ctime>
#include <memory>
#include <stdexcept>
#include <system_error>

#include "gompeifield/util/crypto.hpp"
#include "gompeifield/util/files.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#else
#include <unistd.h>
#endif

namespace gompeifield::tls {

namespace fs = std::filesystem;

namespace {

struct Free {
  void operator()(BIO* p) const { BIO_free_all(p); }
  void operator()(EVP_PKEY* p) const { EVP_PKEY_free(p); }
  void operator()(X509* p) const { X509_free(p); }
  void operator()(X509_EXTENSION* p) const { X509_EXTENSION_free(p); }
  void operator()(BIGNUM* p) const { BN_free(p); }
};
template <typename T>
using Ptr = std::unique_ptr<T, Free>;

[[noreturn]] void fail(const std::string& what) { throw std::runtime_error("TLS: " + what); }

std::string bioString(BIO* bio) {
  char* data = nullptr;
  const long len = BIO_get_mem_data(bio, &data);
  return std::string(data, static_cast<std::size_t>(len));
}

Ptr<X509> parseCertificate(std::string_view pem) {
  Ptr<BIO> bio(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())));
  if (!bio) {
    return nullptr;  // LCOV_EXCL_LINE: only fails out of memory
  }
  return Ptr<X509>(PEM_read_bio_X509(bio.get(), nullptr, nullptr, nullptr));
}

Ptr<EVP_PKEY> parseKey(std::string_view pem) {
  Ptr<BIO> bio(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())));
  if (!bio) {
    return nullptr;  // LCOV_EXCL_LINE: only fails out of memory
  }
  return Ptr<EVP_PKEY>(PEM_read_bio_PrivateKey(bio.get(), nullptr, nullptr, nullptr));
}

void addExtension(X509* cert, int nid, const std::string& value) {
  X509V3_CTX ctx;
  X509V3_set_ctx_nodb(&ctx);
  X509V3_set_ctx(&ctx, cert, cert, nullptr, nullptr, 0);
  Ptr<X509_EXTENSION> ext(X509V3_EXT_conf_nid(nullptr, &ctx, nid, value.c_str()));
  // LCOV_EXCL_BR_LINE: adding one only fails out of memory
  if (!ext || X509_add_ext(cert, ext.get(), -1) != 1) {
    fail("can't add extension " + std::string(OBJ_nid2sn(nid)) + " = " + value);
  }
}

int daysUntilExpiry(X509* cert) {
  int days = 0;
  int seconds = 0;
  if (ASN1_TIME_diff(&days, &seconds, nullptr, X509_get0_notAfter(cert)) != 1) {
    return 0;  // LCOV_EXCL_LINE: a certificate that parsed has a valid date
  }
  return days;
}

std::string hostName() {
  char name[256] = {};
#ifdef _WIN32
  DWORD size = sizeof(name);
  if (!GetComputerNameExA(ComputerNameDnsHostname, name, &size)) {
    return {};
  }
#else
  if (::gethostname(name, sizeof(name) - 1) != 0) {
    return {};  // LCOV_EXCL_LINE: the buffer is always long enough
  }
#endif
  std::string host(name);
  // Keep only names that are valid in a DNS SAN.
  for (const char c : host) {
    // LCOV_EXCL_BR_LINE: depends on the name of the machine running the tests
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                    c == '-' || c == '.';
    // LCOV_EXCL_START: depends on the name of the machine running the tests
    if (!ok) {
      return {};
    }
    // LCOV_EXCL_STOP
  }
  return host;
}

}  // namespace

SubjectNames defaultSubjectNames(const std::string& bindAddress) {
  SubjectNames names;
  names.dns.push_back("localhost");
  const auto host = hostName();
  // LCOV_EXCL_BR_LINE: depends on the name of the machine running the tests
  if (!host.empty() && host != "localhost") {
    names.dns.push_back(host);
    // LCOV_EXCL_BR_LINE: depends on the name of the machine running the tests
    if (host.find('.') == std::string::npos) {
      names.dns.push_back(host + ".local");
    }
  }
  names.ips = {"127.0.0.1", "::1"};
  if (!bindAddress.empty() && bindAddress != "0.0.0.0" && bindAddress != "::" &&
      bindAddress != "127.0.0.1" && bindAddress != "::1") {
    names.ips.push_back(bindAddress);
  }
  return names;
}

Pem generateSelfSigned(const std::string& commonName, const SubjectNames& names, int validityDays) {
  Ptr<EVP_PKEY> key(EVP_EC_gen("P-256"));
  if (!key) {
    fail("can't make an EC P-256 key");  // LCOV_EXCL_LINE: only fails if OpenSSL is broken
  }
  Ptr<X509> cert(X509_new());
  if (!cert || X509_set_version(cert.get(), X509_VERSION_3) != 1) {
    fail("can't make a certificate");  // LCOV_EXCL_LINE: only fails if OpenSSL is broken
  }

  // Random positive 128-bit serial (RFC 5280: unique per issuer, at most 20 bytes).
  unsigned char serialBytes[16];
  if (RAND_bytes(serialBytes, sizeof(serialBytes)) != 1) {
    fail("no randomness for the serial number");  // LCOV_EXCL_LINE: needs a broken OpenSSL
  }
  serialBytes[0] &= 0x7f;
  Ptr<BIGNUM> serial(BN_bin2bn(serialBytes, sizeof(serialBytes), nullptr));
  if (!serial || !BN_to_ASN1_INTEGER(serial.get(), X509_get_serialNumber(cert.get()))) {
    fail("can't set the serial number");  // LCOV_EXCL_LINE: only fails if OpenSSL is broken
  }

  // Backdated an hour so a hub with a slightly fast clock still works.
  X509_gmtime_adj(X509_getm_notBefore(cert.get()), -3600);
  X509_time_adj_ex(X509_getm_notAfter(cert.get()), validityDays, 0, nullptr);

  X509_NAME* subject = X509_get_subject_name(cert.get());
  X509_NAME_add_entry_by_txt(subject, "O", MBSTRING_UTF8,
                             reinterpret_cast<const unsigned char*>("GompeiField"), -1, -1, 0);
  X509_NAME_add_entry_by_txt(subject, "CN", MBSTRING_UTF8,
                             reinterpret_cast<const unsigned char*>(commonName.c_str()), -1, -1, 0);
  X509_set_issuer_name(cert.get(), subject);
  X509_set_pubkey(cert.get(), key.get());

  std::string san;
  for (const auto& dns : names.dns) {
    san += (san.empty() ? "DNS:" : ",DNS:") + dns;
  }
  for (const auto& ip : names.ips) {
    san += (san.empty() ? "IP:" : ",IP:") + ip;
  }
  addExtension(cert.get(), NID_basic_constraints, "critical,CA:FALSE");
  addExtension(cert.get(), NID_key_usage, "critical,digitalSignature");
  addExtension(cert.get(), NID_ext_key_usage, "serverAuth");
  addExtension(cert.get(), NID_subject_key_identifier, "hash");
  if (!san.empty()) {
    addExtension(cert.get(), NID_subject_alt_name, san);
  }
  if (X509_sign(cert.get(), key.get(), EVP_sha256()) <= 0) {
    fail("can't sign the certificate");  // LCOV_EXCL_LINE: only fails if OpenSSL is broken
  }

  Pem pem;
  Ptr<BIO> certBio(BIO_new(BIO_s_mem()));
  Ptr<BIO> keyBio(BIO_new(BIO_s_mem()));
  // LCOV_EXCL_BR_LINE: only fails if OpenSSL is broken
  if (!certBio || !keyBio || PEM_write_bio_X509(certBio.get(), cert.get()) != 1 ||
      // LCOV_EXCL_BR_LINE: only fails if OpenSSL is broken
      PEM_write_bio_PrivateKey(keyBio.get(), key.get(), nullptr, nullptr, 0, nullptr, nullptr) !=
          1) {
    fail("can't write PEM");  // LCOV_EXCL_LINE: only fails if OpenSSL is broken
  }
  pem.certificate = bioString(certBio.get());
  pem.privateKey = bioString(keyBio.get());
  return pem;
}

std::string fingerprintSha256(std::string_view certificatePem) {
  const auto cert = parseCertificate(certificatePem);
  if (!cert) {
    return {};
  }
  unsigned char* der = nullptr;
  const int len = i2d_X509(cert.get(), &der);
  if (len <= 0) {
    return {};  // LCOV_EXCL_LINE: only fails out of memory
  }
  const auto digest = util::sha256(
      std::string_view(reinterpret_cast<const char*>(der), static_cast<std::size_t>(len)));
  OPENSSL_free(der);
  std::string hex = util::toHex(digest);
  std::string out;
  for (std::size_t i = 0; i < hex.size(); i += 2) {
    if (i != 0) {
      out.push_back(':');
    }
    out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(hex[i]))));
    out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(hex[i + 1]))));
  }
  return out;
}

Material loadExisting(const fs::path& certificate, const fs::path& privateKey) {
  Material m;
  const auto certPem = util::readFile(certificate);
  const auto keyPem = util::readFile(privateKey);
  if (!certPem) {
    m.error = "can't read " + certificate.string();
    return m;
  }
  if (!keyPem) {
    m.error = "can't read " + privateKey.string();
    return m;
  }
  const auto cert = parseCertificate(*certPem);
  if (!cert) {
    m.error = certificate.string() + " isn't a PEM certificate";
    return m;
  }
  const auto key = parseKey(*keyPem);
  if (!key) {
    m.error = privateKey.string() + " isn't an unencrypted PEM private key";
    return m;
  }
  if (X509_check_private_key(cert.get(), key.get()) != 1) {
    m.error = privateKey.string() + " doesn't belong to " + certificate.string();
    return m;
  }
  m.certificate = certificate;
  m.privateKey = privateKey;
  m.fingerprint = fingerprintSha256(*certPem);
  m.daysLeft = daysUntilExpiry(cert.get());
  return m;
}

Material loadOrCreate(const fs::path& dir, const std::string& commonName,
                      const SubjectNames& names) {
  const auto certPath = dir / "cert.pem";
  const auto keyPath = dir / "key.pem";
  std::error_code ec;
  const bool haveCert = fs::exists(certPath, ec);
  const bool haveKey = fs::exists(keyPath, ec);
  if (haveCert || haveKey) {
    if (!haveCert || !haveKey) {
      Material m;
      m.error = "found only " + (haveCert ? certPath : keyPath).string() +
                "; restore the other file, or remove it to make a new certificate (clients that "
                "pinned the old fingerprint will need the new one)";
      return m;
    }
    return loadExisting(certPath, keyPath);
  }

  Pem pem;
  try {
    pem = generateSelfSigned(commonName, names);
  } catch (const std::exception& e) {
    Material m;
    m.error = e.what();
    return m;
  }
  std::string error;
  // Key first: a certificate without its key would block the next start.
  if (!util::writeFileAtomic(keyPath, pem.privateKey, &error, util::FileAccess::kOwnerOnly) ||
      !util::writeFileAtomic(certPath, pem.certificate, &error)) {
    fs::remove(keyPath, ec);
    Material m;
    m.error = error;
    return m;
  }
  auto m = loadExisting(certPath, keyPath);
  m.generated = m.ok();
  return m;
}

}  // namespace gompeifield::tls
