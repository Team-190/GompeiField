#include "gompeifield/hub/hub_config.hpp"

#include <gtest/gtest.h>

#include <map>

#include "temp_dir.hpp"

namespace gompeifield::hub {
namespace {

namespace fs = std::filesystem;

std::optional<std::string> parse(std::string_view text, HubOptions& options,
                                 const std::map<std::string, std::string>& env = {}) {
  return parseHubConfig(text, "/base/dir", options, [&](const std::string& name) {
    const auto it = env.find(name);
    return it == env.end() ? std::nullopt : std::optional<std::string>(it->second);
  });
}

TEST(HubConfig, ReadsEveryKey) {
  HubOptions options;
  const auto error = parse(R"(
tools_dirs = ["/usr/lib/gompeifield/tools", "local-tools"]
data_dir = "/var/lib/gompeifield"
bundles_dir = "my-bundles"
bind = "10.1.90.5"
http_port = 5900
nt_port = 5910
tls = false
tls_cert = "certs/hub.pem"
tls_key = "certs/hub.key"
mdns = false
autostart = false
python = "py/bin/python3"
python_path = ["/usr/lib/gompeifield/python", "sdk"]
)",
                           options);
  ASSERT_FALSE(error) << *error;
  ASSERT_EQ(options.toolsDirs.size(), 2U);
  EXPECT_EQ(options.toolsDirs[0], fs::path("/usr/lib/gompeifield/tools"));
  EXPECT_EQ(options.toolsDirs[1], fs::path("/base/dir/local-tools"));
  EXPECT_EQ(options.dataDir, fs::path("/var/lib/gompeifield"));
  EXPECT_EQ(options.bundlesDir, fs::path("/base/dir/my-bundles"));
  EXPECT_EQ(options.bindAddress, "10.1.90.5");
  EXPECT_EQ(options.httpPort, 5900);
  EXPECT_EQ(options.ntPort, 5910);
  EXPECT_FALSE(options.tls);
  EXPECT_EQ(options.tlsCert, fs::path("/base/dir/certs/hub.pem"));
  EXPECT_EQ(options.tlsKey, fs::path("/base/dir/certs/hub.key"));
  EXPECT_FALSE(options.mdns);
  EXPECT_FALSE(options.autostart);
  EXPECT_EQ(options.python, fs::path("/base/dir/py/bin/python3"));
  EXPECT_EQ(options.pythonPath,
            (std::vector<fs::path>{"/usr/lib/gompeifield/python", "/base/dir/sdk"}));
}

TEST(HubConfig, KeepsDefaultsForMissingKeys) {
  HubOptions options;
  ASSERT_FALSE(parse("http_port = 0\n", options));
  EXPECT_EQ(options.httpPort, 0);
  EXPECT_EQ(options.ntPort, 5810);
  EXPECT_TRUE(options.tls);
  ASSERT_EQ(options.toolsDirs.size(), 1U);
  EXPECT_EQ(options.toolsDirs[0], fs::path("tools"));
}

TEST(HubConfig, ExpandsEnvironmentVariablesInPaths) {
  HubOptions options;
  ASSERT_FALSE(parse(R"(data_dir = "${ProgramData}/GompeiField")", options,
                     {{"ProgramData", "/c/ProgramData"}}));
  EXPECT_EQ(options.dataDir, fs::path("/c/ProgramData/GompeiField"));

  HubOptions unset;
  const auto error = parse(R"(data_dir = "${NOPE}/x")", unset);
  ASSERT_TRUE(error);
  EXPECT_NE(error->find("data_dir: environment variable NOPE isn't set"), std::string::npos)
      << *error;
  EXPECT_EQ(unset.dataDir, fs::path("gompeifield-data"));  // untouched on error
}

TEST(HubConfig, RejectsBadValuesAndUnknownKeys) {
  const std::pair<std::string_view, std::string_view> cases[] = {
      {"http_port = 70000", "http_port: must be a port number"},
      {"http_port = \"5800\"", "http_port: must be a port number"},
      {"nt_port = 0", "nt_port: must be a port number (1-65535)"},
      {"tls = \"yes\"", "tls: must be true or false"},
      {"tools_dirs = \"tools\"", "tools_dirs: must be a list of paths"},
      {"tools_dirs = [1]", "tools_dirs: must be a string"},
      {"python_path = \"sdk\"", "python_path: must be a list of paths"},
      {"python_path = [1]", "python_path: must be a string"},
      {"bind = 5", "bind: must be a string"},
      {"data_dir = \"${unclosed\"", "unclosed ${"},
      {"tools_dir = \"x\"", "tools_dir: unknown key"},
      {"http_port = ", "line 1"},
  };
  for (const auto& [text, expected] : cases) {
    HubOptions options;
    const auto error = parse(text, options);
    ASSERT_TRUE(error) << text;
    EXPECT_NE(error->find(expected), std::string::npos) << text << " -> " << *error;
  }
}

TEST(HubConfig, LoadsAFileRelativeToItsDirectory) {
  gompeifield::testing::TempDir tmp;
  tmp.write("etc/gompeifieldd.toml", "data_dir = \"../data\"\n");
  HubOptions options;
  ASSERT_FALSE(loadHubConfig(tmp.path() / "etc" / "gompeifieldd.toml", options));
  EXPECT_EQ(options.dataDir, (fs::absolute(tmp.path()) / "data").lexically_normal());

  const auto missing = loadHubConfig(tmp.path() / "nope.toml", options);
  ASSERT_TRUE(missing);
  EXPECT_NE(missing->find("can't read the hub config file"), std::string::npos);
}

TEST(HubConfig, AFilesErrorsNameTheFile) {
  gompeifield::testing::TempDir tmp;
  HubOptions options;
  // PATH is set everywhere; what matters is that the real environment is read.
  tmp.write("env.toml", "data_dir = \"${PATH}\"\n");
  EXPECT_FALSE(loadHubConfig(tmp.path() / "env.toml", options));
  EXPECT_EQ(options.dataDir.string().find("${"), std::string::npos);

  tmp.write("unset.toml", "data_dir = \"${GF_NOT_SET_ANYWHERE}\"\n");
  const auto unset = loadHubConfig(tmp.path() / "unset.toml", options);
  ASSERT_TRUE(unset);
  EXPECT_NE(unset->find("GF_NOT_SET_ANYWHERE isn't set"), std::string::npos) << *unset;

  tmp.write("bad.toml", "tls = 5\n");
  const auto error = loadHubConfig(tmp.path() / "bad.toml", options);
  ASSERT_TRUE(error);
  EXPECT_NE(error->find("bad.toml: tls: must be true or false"), std::string::npos) << *error;
}

}  // namespace
}  // namespace gompeifield::hub
