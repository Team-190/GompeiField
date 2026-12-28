#include "gompeifield/tls/certificate.hpp"

#include <gtest/gtest.h>
#include <openssl/bio.h>
#include <openssl/pem.h>
#include <openssl/x509v3.h>

#include <memory>

#include "faults.hpp"
#include "gompeifield/util/files.hpp"
#include "temp_dir.hpp"

namespace gompeifield::tls {
namespace {

using gompeifield::testing::TempDir;
namespace fs = std::filesystem;

std::unique_ptr<X509, decltype(&X509_free)> parse(const std::string& pem) {
  std::unique_ptr<BIO, decltype(&BIO_free_all)> bio(
      BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())), BIO_free_all);
  return {PEM_read_bio_X509(bio.get(), nullptr, nullptr, nullptr), X509_free};
}

std::vector<std::string> subjectAltNames(X509* cert) {
  std::vector<std::string> out;
  auto* names =
      static_cast<GENERAL_NAMES*>(X509_get_ext_d2i(cert, NID_subject_alt_name, nullptr, nullptr));
  for (int i = 0; i < sk_GENERAL_NAME_num(names); ++i) {
    const GENERAL_NAME* name = sk_GENERAL_NAME_value(names, i);
    if (name->type == GEN_DNS) {
      out.push_back("DNS:" + std::string(reinterpret_cast<const char*>(
                                 ASN1_STRING_get0_data(name->d.dNSName))));
    } else if (name->type == GEN_IPADD) {
      out.push_back("IP:" + std::to_string(ASN1_STRING_length(name->d.iPAddress)) + "-byte");
    }
  }
  GENERAL_NAMES_free(names);
  return out;
}

TEST(Certificate, SelfSignedHasServerNamesAndUsage) {
  SubjectNames names;
  names.dns = {"localhost", "field-hub.local"};
  names.ips = {"127.0.0.1", "::1", "10.1.90.2"};
  const auto pem = generateSelfSigned("GompeiField hub (test)", names, 30);
  EXPECT_NE(pem.certificate.find("BEGIN CERTIFICATE"), std::string::npos);
  EXPECT_NE(pem.privateKey.find("BEGIN PRIVATE KEY"), std::string::npos);

  const auto cert = parse(pem.certificate);
  ASSERT_NE(cert, nullptr);
  EXPECT_EQ(subjectAltNames(cert.get()),
            (std::vector<std::string>{"DNS:localhost", "DNS:field-hub.local", "IP:4-byte",
                                      "IP:16-byte", "IP:4-byte"}));
  EXPECT_EQ(X509_check_purpose(cert.get(), X509_PURPOSE_SSL_SERVER, 0), 1);
  EXPECT_EQ(X509_check_ca(cert.get()), 0);  // a leaf, not a CA
  EXPECT_EQ(X509_check_host(cert.get(), "field-hub.local", 0, 0, nullptr), 1);
  EXPECT_EQ(X509_check_ip_asc(cert.get(), "10.1.90.2", 0), 1);
  EXPECT_NE(X509_check_host(cert.get(), "other.local", 0, 0, nullptr), 1);
}

TEST(Certificate, FingerprintIsColonHexSha256) {
  const auto pem = generateSelfSigned("t", {{"localhost"}, {"127.0.0.1"}}, 1);
  const auto fp = fingerprintSha256(pem.certificate);
  ASSERT_EQ(fp.size(), 95U);  // 32 bytes as "AB:" * 31 + "AB"
  EXPECT_EQ(fp[2], ':');
  EXPECT_EQ(fp, fingerprintSha256(pem.certificate));
  EXPECT_NE(fp, fingerprintSha256(generateSelfSigned("t", {{"localhost"}, {}}, 1).certificate));
  EXPECT_EQ(fingerprintSha256("not a certificate"), "");
}

TEST(Certificate, LoadOrCreateMakesOnceThenReuses) {
  TempDir tmp;
  const auto dir = tmp.path() / "tls";
  const auto first = loadOrCreate(dir, "hub", defaultSubjectNames("0.0.0.0"));
  ASSERT_TRUE(first.ok()) << first.error;
  EXPECT_TRUE(first.generated);
  EXPECT_GT(first.daysLeft, kDefaultValidityDays - 2);
#ifndef _WIN32
  const auto perms = fs::status(dir / "key.pem").permissions();
  EXPECT_EQ(perms & (fs::perms::group_all | fs::perms::others_all), fs::perms::none);
#endif

  const auto second = loadOrCreate(dir, "hub", defaultSubjectNames("0.0.0.0"));
  ASSERT_TRUE(second.ok()) << second.error;
  EXPECT_FALSE(second.generated);
  EXPECT_EQ(second.fingerprint, first.fingerprint);
}

TEST(Certificate, RefusesToReplaceOrMismatch) {
  TempDir tmp;
  const auto dir = tmp.path() / "tls";
  ASSERT_TRUE(loadOrCreate(dir, "hub", {{"localhost"}, {}}).ok());
  const auto keep = util::readFile(dir / "cert.pem");

  // A key from another certificate.
  const auto other = generateSelfSigned("other", {{"localhost"}, {}}, 1);
  tmp.write("tls/key.pem", other.privateKey);
  const auto mismatch = loadOrCreate(dir, "hub", {{"localhost"}, {}});
  EXPECT_FALSE(mismatch.ok());
  EXPECT_NE(mismatch.error.find("doesn't belong"), std::string::npos) << mismatch.error;

  fs::remove(dir / "key.pem");
  const auto half = loadOrCreate(dir, "hub", {{"localhost"}, {}});
  EXPECT_FALSE(half.ok());
  EXPECT_NE(half.error.find("found only"), std::string::npos) << half.error;
  EXPECT_EQ(util::readFile(dir / "cert.pem"), keep);  // untouched

  tmp.write("garbage/cert.pem", "nope");
  tmp.write("garbage/key.pem", "nope");
  EXPECT_FALSE(loadExisting(tmp.path() / "garbage/cert.pem", tmp.path() / "garbage/key.pem").ok());
}

TEST(Certificate, SaysWhichFileItCantUse) {
  TempDir tmp;
  const auto pem = generateSelfSigned("t", {{"localhost"}, {}}, 1);
  tmp.write("cert.pem", pem.certificate);
  tmp.write("garbage.pem", "nope");
  const auto error = [&](const char* cert, const char* key) {
    const auto material = loadExisting(tmp.path() / cert, tmp.path() / key);
    EXPECT_FALSE(material.ok());
    return material.error;
  };
  EXPECT_NE(error("missing.pem", "garbage.pem").find("can't read"), std::string::npos);
  EXPECT_NE(error("cert.pem", "missing.pem").find("can't read"), std::string::npos);
  EXPECT_NE(error("cert.pem", "garbage.pem").find("isn't an unencrypted PEM private key"),
            std::string::npos);
}

TEST(Certificate, SaysWhyItCantMakeOne) {
  TempDir tmp;
  const auto badName = loadOrCreate(tmp.path() / "tls", "hub", {{}, {"not an address"}});
  EXPECT_FALSE(badName.ok());
  EXPECT_NE(badName.error.find("can't add extension"), std::string::npos) << badName.error;

  tmp.write("a-file", "x");
  const auto noFolder = loadOrCreate(tmp.path() / "a-file" / "tls", "hub", {{"localhost"}, {}});
  EXPECT_FALSE(noFolder.ok());
  EXPECT_NE(noFolder.error.find("can't create"), std::string::npos) << noFolder.error;
}

TEST(Certificate, DefaultNamesCoverLoopbackAndBindAddress) {
  const auto any = defaultSubjectNames("0.0.0.0");
  EXPECT_EQ(any.dns.front(), "localhost");
  EXPECT_EQ(any.ips, (std::vector<std::string>{"127.0.0.1", "::1"}));
  const auto specific = defaultSubjectNames("10.1.90.2");
  EXPECT_EQ(specific.ips.back(), "10.1.90.2");
}

TEST(Certificate, NamesTheAddressTheHubListensOn) {
  for (const char* everywhere : {"", "0.0.0.0", "::", "127.0.0.1", "::1"}) {
    EXPECT_EQ(defaultSubjectNames(everywhere).ips, (std::vector<std::string>{"127.0.0.1", "::1"}))
        << everywhere;
  }
  EXPECT_EQ(defaultSubjectNames("10.1.90.5").ips,
            (std::vector<std::string>{"127.0.0.1", "::1", "10.1.90.5"}));
}

TEST(Certificate, CanBeMadeWithoutNames) {
  const auto cert = parse(generateSelfSigned("nameless", {}, 1).certificate);
  ASSERT_NE(cert, nullptr);
  EXPECT_LT(X509_get_ext_by_NID(cert.get(), NID_subject_alt_name, -1), 0);
}

TEST(Certificate, AKeyWithoutItsCertificateIsKept) {
  TempDir tmp;
  tmp.write("tls/key.pem", "precious");
  const auto half = loadOrCreate(tmp.path() / "tls", "hub", {{"localhost"}, {}});
  EXPECT_FALSE(half.ok());
  EXPECT_NE(half.error.find("found only " + (tmp.path() / "tls" / "key.pem").string()),
            std::string::npos)
      << half.error;
  EXPECT_EQ(util::readFile(tmp.path() / "tls" / "key.pem"), "precious");
}

#ifndef _WIN32
TEST(Certificate, LeavesNoKeyBehindWhenItCantWriteTheCertificate) {
  // The longest path there can be: key.pem fits in it, and cert.pem doesn't.
  TempDir tmp;
  auto dir = gompeifield::testing::deepFolder(tmp.path());
  constexpr std::size_t kLongest = 4095;
  const std::size_t room = kLongest - std::string("/key.pem.tmp-12345678").size();
  dir /= std::string(room - dir.string().size() - 1, 't');
  const auto material = loadOrCreate(dir, "hub", {{"localhost"}, {}});
  EXPECT_FALSE(material.ok());
  EXPECT_NE(material.error.find("cert.pem"), std::string::npos) << material.error;
  EXPECT_FALSE(fs::exists(dir / "key.pem"));
}
#endif

}  // namespace
}  // namespace gompeifield::tls
