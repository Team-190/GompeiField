#include "gompeifield/sdk/environment.hpp"

#include <gtest/gtest.h>

#include <cstdlib>
#include <string>

#include "gompeifield/sdk/errors.hpp"

namespace gompeifield::sdk {
namespace {

void setEnv(const char* name, const char* value) {
#ifdef _WIN32
  _putenv_s(name, value == nullptr ? "" : value);
#else
  if (value == nullptr) {
    unsetenv(name);
  } else {
    setenv(name, value, 1);
  }
#endif
}

class EnvironmentTest : public ::testing::Test {
 protected:
  void SetUp() override {
    setEnv("GOMPEIFIELD_HUB_URL", "https://127.0.0.1:5800/");
    setEnv("GOMPEIFIELD_HUB_CA", "/data/tls/cert.pem");
    setEnv("GOMPEIFIELD_TOOL_ID", "hellofield");
    setEnv("GOMPEIFIELD_TOKEN", "tok");
    setEnv("GOMPEIFIELD_NT_SERVER", "127.0.0.1:5810");
    setEnv("GOMPEIFIELD_DATA_DIR", "/data/tools/hellofield/data");
    setEnv("GOMPEIFIELD_LOG_LEVEL", "warn");
  }
  void TearDown() override {
    for (const char* name :
         {"GOMPEIFIELD_HUB_URL", "GOMPEIFIELD_HUB_CA", "GOMPEIFIELD_TOOL_ID", "GOMPEIFIELD_TOKEN",
          "GOMPEIFIELD_NT_SERVER", "GOMPEIFIELD_DATA_DIR", "GOMPEIFIELD_LOG_LEVEL"}) {
      setEnv(name, nullptr);
    }
  }
};

TEST_F(EnvironmentTest, ReadsEverything) {
  const auto env = Environment::fromProcess();
  EXPECT_EQ(env.hubUrl, "https://127.0.0.1:5800");
  EXPECT_EQ(env.webSocketUrl(), "wss://127.0.0.1:5800/api/v1/ws");
  EXPECT_EQ(env.hubCa, "/data/tls/cert.pem");
  EXPECT_EQ(env.toolId, "hellofield");
  EXPECT_EQ(env.token, "tok");
  EXPECT_EQ(env.ntHost, "127.0.0.1");
  EXPECT_EQ(env.ntPort, 5810U);
  EXPECT_EQ(env.dataDir, "/data/tools/hellofield/data");
  EXPECT_EQ(env.logLevel, LogLevel::kWarn);
}

TEST_F(EnvironmentTest, PlainHttpAndIpv6) {
  setEnv("GOMPEIFIELD_HUB_URL", "http://[::1]:5800");
  setEnv("GOMPEIFIELD_NT_SERVER", "[::1]:5810");
  setEnv("GOMPEIFIELD_HUB_CA", nullptr);
  setEnv("GOMPEIFIELD_LOG_LEVEL", nullptr);
  const auto env = Environment::fromProcess();
  EXPECT_EQ(env.webSocketUrl(), "ws://[::1]:5800/api/v1/ws");
  EXPECT_EQ(env.ntHost, "::1");
  EXPECT_TRUE(env.hubCa.empty());
  EXPECT_EQ(env.logLevel, LogLevel::kInfo);
}

TEST_F(EnvironmentTest, OnlyTakesBracketsOffInPairs) {
  setEnv("GOMPEIFIELD_NT_SERVER", "[::1:5810");
  EXPECT_EQ(Environment::fromProcess().ntHost, "[::1");
}

TEST(Environment, KeepsAnyOtherAddressAsItIs) {
  Environment env;
  env.hubUrl = "ws://127.0.0.1:5800";
  EXPECT_EQ(env.webSocketUrl(), "ws://127.0.0.1:5800/api/v1/ws");
}

TEST_F(EnvironmentTest, ReadsEveryLogLevel) {
  for (const auto level : {LogLevel::kDebug, LogLevel::kInfo, LogLevel::kWarn, LogLevel::kError}) {
    setEnv("GOMPEIFIELD_LOG_LEVEL", toString(level));
    EXPECT_EQ(Environment::fromProcess().logLevel, level) << toString(level);
  }
}

TEST_F(EnvironmentTest, NamesWhatIsMissingOrWrong) {
  setEnv("GOMPEIFIELD_TOKEN", nullptr);
  try {
    (void)Environment::fromProcess();
    FAIL() << "expected SdkError";
  } catch (const SdkError& e) {
    EXPECT_NE(std::string(e.what()).find("GOMPEIFIELD_TOKEN"), std::string::npos);
  }
  setEnv("GOMPEIFIELD_TOKEN", "");  // as good as missing
  EXPECT_THROW((void)Environment::fromProcess(), SdkError);
  setEnv("GOMPEIFIELD_TOKEN", "tok");
  for (const char* server : {"127.0.0.1:0", "127.0.0.1:65536", ":5810"}) {
    setEnv("GOMPEIFIELD_NT_SERVER", server);
    EXPECT_THROW((void)Environment::fromProcess(), SdkError) << server;
  }
  setEnv("GOMPEIFIELD_NT_SERVER", "no-port");
  EXPECT_THROW((void)Environment::fromProcess(), SdkError);
  setEnv("GOMPEIFIELD_NT_SERVER", "127.0.0.1:nt");
  EXPECT_THROW((void)Environment::fromProcess(), SdkError);
  setEnv("GOMPEIFIELD_NT_SERVER", "127.0.0.1:5810");
  setEnv("GOMPEIFIELD_HUB_URL", "ftp://x");
  EXPECT_THROW((void)Environment::fromProcess(), SdkError);
}

}  // namespace
}  // namespace gompeifield::sdk
