#include "gompeifield/hub/auth.hpp"

#include <gtest/gtest.h>

#include <thread>

#include "temp_dir.hpp"

namespace gompeifield::hub {
namespace {

using gompeifield::testing::TempDir;

TEST(Password, HashesAndVerifies) {
  const auto record = hashPassword("field-pass", 1000);
  EXPECT_EQ(record["algorithm"].as<std::string>(), "pbkdf2-sha256");
  EXPECT_TRUE(verifyPassword(record, "field-pass"));
  EXPECT_FALSE(verifyPassword(record, "field-pasS"));
  EXPECT_FALSE(verifyPassword(record, ""));
  // Salts differ, so the same password hashes differently.
  EXPECT_NE(hashPassword("field-pass", 1000)["hash"], record["hash"]);
  EXPECT_FALSE(verifyPassword(jsoncons::json::parse(R"({"algorithm":"md5"})"), "x"));
}

TEST(Password, FileRoundTrip) {
  TempDir tmp;
  const auto file = tmp.path() / "auth.json";
  EXPECT_FALSE(readPasswordFile(file).has_value());
  std::string error;
  ASSERT_TRUE(writePasswordFile(file, "secret", 1000, &error)) << error;
  const auto record = readPasswordFile(file);
  ASSERT_TRUE(record.has_value());
  EXPECT_TRUE(verifyPassword(*record, "secret"));
}

TEST(SessionStore, CreatesChecksRevokesAndExpires) {
  SessionStore store(std::chrono::seconds(1));
  const auto token = store.create();
  EXPECT_EQ(token.size(), 64U);
  EXPECT_TRUE(store.check(token));
  EXPECT_FALSE(store.check(""));
  EXPECT_FALSE(store.check("nope"));
  store.revoke(token);
  EXPECT_FALSE(store.check(token));

  const auto expiring = store.create();
  std::this_thread::sleep_for(std::chrono::milliseconds(1100));
  EXPECT_FALSE(store.check(expiring));

  const auto forgotten = store.create();
  std::this_thread::sleep_for(std::chrono::milliseconds(1100));
  EXPECT_TRUE(store.check(store.create()));  // which also clears out the expired ones
  EXPECT_FALSE(store.check(forgotten));
}

TEST(ToolTokens, OneLiveTokenPerTool) {
  ToolTokens tokens;
  const auto first = tokens.issue("hellofield");
  EXPECT_EQ(tokens.toolFor(first), "hellofield");
  const auto second = tokens.issue("hellofield");
  EXPECT_FALSE(tokens.toolFor(first).has_value());
  EXPECT_EQ(tokens.toolFor(second), "hellofield");
  tokens.revoke("hellofield");
  EXPECT_FALSE(tokens.toolFor(second).has_value());
  EXPECT_FALSE(tokens.toolFor("").has_value());
}

TEST(SessionCookie, FindsGfSession) {
  EXPECT_EQ(sessionCookie("gf_session=abc"), "abc");
  EXPECT_EQ(sessionCookie("theme=dark; gf_session=abc; other=1"), "abc");
  EXPECT_EQ(sessionCookie("xgf_session=abc"), "");
  EXPECT_EQ(sessionCookie(""), "");
  EXPECT_EQ(sessionCookie("theme=dark;  "), "");
}

TEST(Password, DamagedRecordsNeverVerify) {
  EXPECT_FALSE(verifyPassword(jsoncons::json::parse(R"({"algorithm":"pbkdf2-sha256"})"), "x"));
  TempDir tmp;
  auto record = hashPassword("x", 1000);
  record["salt"] = "not hex";
  EXPECT_FALSE(verifyPassword(record, "x"));
  record["iterations"] = 0;
  EXPECT_FALSE(verifyPassword(record, "x"));
  tmp.write("list.json", "[]");
  tmp.write("no-hash.json", "{}");
  EXPECT_FALSE(readPasswordFile(tmp.path() / "no-hash.json").has_value());
  tmp.write("garbage.json", "{not json");
  EXPECT_FALSE(readPasswordFile(tmp.path() / "list.json").has_value());
  EXPECT_FALSE(readPasswordFile(tmp.path() / "garbage.json").has_value());
}

}  // namespace
}  // namespace gompeifield::hub
