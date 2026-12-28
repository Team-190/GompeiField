#include "gompeifield/util/crypto.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace gompeifield::util {
namespace {

std::span<const std::uint8_t> bytes(const std::string& s) {
  return {reinterpret_cast<const std::uint8_t*>(s.data()), s.size()};
}

// FIPS 180-4 / NIST CAVP examples.
TEST(Sha256, KnownVectors) {
  EXPECT_EQ(toHex(sha256("")), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  EXPECT_EQ(toHex(sha256("abc")),
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  EXPECT_EQ(toHex(sha256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")),
            "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
  EXPECT_EQ(toHex(sha256(std::string(1000000, 'a'))),
            "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

TEST(Sha256, IncrementalMatchesOneShot) {
  const std::string text = "The quick brown fox jumps over the lazy dog, repeatedly, 1234567890.";
  for (std::size_t split = 0; split <= text.size(); ++split) {
    Sha256 hasher;
    hasher.update(std::string_view(text).substr(0, split));
    hasher.update(std::string_view(text).substr(split));
    ASSERT_EQ(hasher.finish(), sha256(text)) << "split at " << split;
  }
}

// RFC 4231 test cases 1, 2 and 6 (key longer than the block size).
TEST(HmacSha256, Rfc4231) {
  const std::vector<std::uint8_t> key1(20, 0x0b);
  EXPECT_EQ(toHex(hmacSha256(key1, bytes("Hi There"))),
            "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
  EXPECT_EQ(toHex(hmacSha256(bytes("Jefe"), bytes("what do ya want for nothing?"))),
            "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
  const std::vector<std::uint8_t> key6(131, 0xaa);
  EXPECT_EQ(
      toHex(hmacSha256(key6, bytes("Test Using Larger Than Block-Size Key - Hash Key First"))),
      "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
}

// PBKDF2-HMAC-SHA256 vectors from RFC 7914 section 11.
TEST(Pbkdf2Sha256, Rfc7914) {
  EXPECT_EQ(toHex(pbkdf2Sha256("passwd", bytes("salt"), 1, 64)),
            "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc"
            "49ca9cccf179b645991664b39d77ef317c71b845b1e30bd509112041d3a19783");
  // A length that isn't a whole number of hashes: the start of the same bytes.
  EXPECT_EQ(toHex(pbkdf2Sha256("passwd", bytes("salt"), 1, 20)),
            "55ac046e56e3089fec1691c22544b605f9418521");
  EXPECT_EQ(toHex(pbkdf2Sha256("Password", bytes("NaCl"), 80000, 64)),
            "4ddcd8f60b98be21830cee5ef22701f9641a4418d04c0414aeff08876b34ab56"
            "a1d425a1225833549adb841b51c9b3176a272bdebba1d078478f62b397f33c8d");
}

TEST(Hex, RoundTripAndRejectsBadInput) {
  std::vector<std::uint8_t> out;
  ASSERT_TRUE(fromHex("00ff7Aa0", out));
  EXPECT_EQ(out, (std::vector<std::uint8_t>{0x00, 0xff, 0x7a, 0xa0}));
  EXPECT_EQ(toHex(out), "00ff7aa0");
  EXPECT_FALSE(fromHex("abc", out));
  // Next to each range of digits, on either side, in either place.
  for (const char* bad : {"zz", "0g", "g0", "/0", ":0", "@0", "G0", "`0"}) {
    EXPECT_FALSE(fromHex(bad, out)) << bad;
  }
}

TEST(Tokens, RandomAndRightLength) {
  const auto a = randomToken();
  const auto b = randomToken();
  EXPECT_EQ(a.size(), 64U);
  EXPECT_NE(a, b);
  EXPECT_EQ(randomToken(3).size(), 6U);
}

TEST(ConstantTimeEquals, Compares) {
  EXPECT_TRUE(constantTimeEquals("abc", "abc"));
  EXPECT_FALSE(constantTimeEquals("abc", "abd"));
  EXPECT_FALSE(constantTimeEquals("abc", "abcd"));
  EXPECT_TRUE(constantTimeEquals("", ""));
}

}  // namespace
}  // namespace gompeifield::util
