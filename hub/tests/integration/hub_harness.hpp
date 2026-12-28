#pragma once

// Runs a real gompeifieldd against tool directories built from gf-test-tool,
// and talks to it over HTTP, WebSocket and NT4 like a dashboard would.

#include <gtest/gtest.h>
#include <httplib.h>

#include <algorithm>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <functional>
#include <jsoncons/json.hpp>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "../temp_dir.hpp"
#include "gompeifield/hub/auth.hpp"
#include "gompeifield/hub/bundle.hpp"
#include "gompeifield/platform/process.hpp"
#include "gompeifield/util/files.hpp"

namespace gompeifield::testing {

using namespace std::chrono_literals;
using jsoncons::json;

inline constexpr const char* kPassword = "correct horse battery";

struct ToolSpec {
  std::string id;
  std::string version = "1.0.0";
  std::string mode = "normal";
  std::string configSchema =
      R"({"type":"object","properties":{"exit_config_error":{"type":"boolean"}},)"
      R"("additionalProperties":false})";
  std::string defaultConfig = R"({"exit_config_error": false})";
  std::string startupTimeout = "5s";
  std::string shutdownTimeout = "2s";
  std::string restart = "on-failure";
  std::vector<std::string> dependsOn;
};

struct Reply {
  int status = 0;
  json body;
  httplib::Headers headers;
};

inline bool waitUntil(const std::function<bool()>& condition,
                      std::chrono::milliseconds timeout = 10s) {
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (std::chrono::steady_clock::now() < deadline) {
    if (condition()) {
      return true;
    }
    std::this_thread::sleep_for(25ms);
  }
  return condition();
}

// A port nothing listens on right now. (httplib::Server can't be used for
// this: a bound but never-listening server keeps its socket open.)
inline int freePort() {
  const auto sock = ::socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = 0;
  int port = 0;
  if (::bind(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
    socklen_t len = sizeof(addr);
    if (::getsockname(sock, reinterpret_cast<sockaddr*>(&addr), &len) == 0) {
      port = ntohs(addr.sin_port);
    }
  }
  httplib::detail::close_socket(sock);
  return port;
}

class HubFixture : public ::testing::Test {
 protected:
  void SetUp() override {
#ifndef _WIN32
    // A hub may answer (413) before taking a whole request body; the write
    // that follows must fail, not end the test process.
    std::signal(SIGPIPE, SIG_IGN);
#endif
  }
  void TearDown() override {
    stopHub();
    if (HasFailure()) {
      const std::lock_guard<std::mutex> lock(logMutex_);
      std::cerr << "---- gompeifieldd output ----\n";
      for (const auto& line : hubLog_) {
        std::cerr << line << "\n";
      }
      std::cerr << "-----------------------------\n";
    }
  }

  [[nodiscard]] const std::filesystem::path& root() const { return tmp_.path(); }
  [[nodiscard]] std::filesystem::path toolsDir() const { return root() / "tools"; }
  [[nodiscard]] std::filesystem::path dataDir() const { return root() / "data"; }

  // Installs a built tool directory (manifest, configs, bin/...) as it is,
  // under its own name.
  void installDirectory(const std::filesystem::path& source) {
    std::filesystem::create_directories(toolsDir());
    std::filesystem::copy(source, toolsDir() / source.filename(),
                          std::filesystem::copy_options::recursive |
                              std::filesystem::copy_options::overwrite_existing);
  }

  void installTool(const ToolSpec& spec) { writeTool(toolsDir() / spec.id, spec); }

  // A .gftool of the tool, as `gompeifield tool pack` would make it.
  std::string bundleOf(const ToolSpec& spec) {
    const auto dir = root() / "bundle-src" / (spec.id + "-" + spec.version + "-" + spec.mode);
    std::filesystem::remove_all(dir);
    writeTool(dir, spec);
    // The manifest lists both platforms, and a bundle must carry an
    // entrypoint for each; the other platform's is a stand-in here.
#ifdef _WIN32
    std::ofstream(dir / "bin" / "gf-test-tool") << "stand-in";
#else
    std::ofstream(dir / "bin" / "gf-test-tool.exe") << "stand-in";
#endif
    const auto out = root() / (spec.id + "-" + spec.version + ".gftool");
    const auto error = hub::bundle::pack(dir, out);
    EXPECT_FALSE(error) << error.value_or("");
    return util::readFile(out).value_or("");
  }

  Reply upload(const std::string& bytes, const std::string& type = "application/octet-stream") {
    if (!client_) {
      ADD_FAILURE() << "upload: the hub isn't running";
      return {};
    }
    httplib::Headers headers;
    if (!cookie_.empty()) {
      headers.emplace("Cookie", cookie_);
    }
    const auto result = client_->Post("/api/v1/tools", headers, bytes, type);
    Reply reply;
    if (!result) {
      ADD_FAILURE() << "upload failed: " << httplib::to_string(result.error());
      return reply;
    }
    reply.status = result->status;
    reply.headers = result->headers;
    if (!result->body.empty()) {
      reply.body = json::parse(result->body);
    }
    return reply;
  }

  void writeTool(const std::filesystem::path& dir, const ToolSpec& spec) {
    std::string deps;
    for (const auto& dep : spec.dependsOn) {
      deps += (deps.empty() ? "\"" : ", \"") + dep + "\"";
    }
    const std::string manifest =
        "[tool]\nid = \"" + spec.id + "\"\nname = \"Test " + spec.id + "\"\nversion = \"" +
        spec.version +
        "\"\nsdk_version = \"1\"\n"
        "[run]\nplatforms = [\"linux-x86_64\", \"windows-x86_64\"]\n"
        "entrypoint.linux-x86_64 = \"bin/gf-test-tool\"\n"
        "entrypoint.windows-x86_64 = \"bin/gf-test-tool.exe\"\n"
        "args = [\"--mode\", \"" +
        spec.mode +
        "\"]\n"
        "startup_timeout = \"" +
        spec.startupTimeout +
        "\"\n"
        "shutdown_timeout = \"" +
        spec.shutdownTimeout +
        "\"\n"
        "restart = \"" +
        spec.restart +
        "\"\n"
        "[requires]\ndepends_on = [" +
        deps +
        "]\n"
        "[config]\nschema = \"config.schema.json\"\ndefault = \"config.default.json\"\n"
        "[[actions]]\nid = \"echo\"\nlabel = \"Echo\"\n"
        "params = { type = \"object\", properties = { n = { type = \"integer\" } }, "
        "additionalProperties = false }\n"
        "[[actions]]\nid = \"fail\"\nlabel = \"Fail\"\n"
        "[[actions]]\nid = \"slow\"\nlabel = \"Slow\"\n";
    const auto write = [&](const char* name, const std::string& contents) {
      std::filesystem::create_directories(dir);
      std::ofstream(dir / name, std::ios::binary) << contents;
    };
    write("gompeifield-tool.toml", manifest);
    write("config.schema.json", spec.configSchema);
    write("config.default.json", spec.defaultConfig);

    const std::filesystem::path tool = GF_TEST_TOOL;
    std::filesystem::create_directories(dir / "bin");
    std::filesystem::copy_file(tool, dir / "bin" / tool.filename(),
                               std::filesystem::copy_options::overwrite_existing);
#ifdef _WIN32
    // The WPILib DLLs sit next to the built test tool.
    for (const auto& entry : std::filesystem::directory_iterator(tool.parent_path())) {
      if (entry.path().extension() == ".dll") {
        std::filesystem::copy_file(entry.path(), dir / "bin" / entry.path().filename(),
                                   std::filesystem::copy_options::overwrite_existing);
      }
    }
#endif
  }

  void setPassword() {
    std::string error;
    ASSERT_TRUE(hub::writePasswordFile(dataDir() / "auth.json", kPassword, 1000, &error)) << error;
  }

  void spawnHub(const std::vector<std::string>& extra) {
    std::filesystem::create_directories(toolsDir());
    ntPort_ = freePort();
    readyFile_ = root() / "ready.json";
    stopFile_ = root() / "stop";
    std::filesystem::remove(readyFile_);
    std::filesystem::remove(stopFile_);
    platform::ProcessSpec spec;
    spec.executable = GF_GOMPEIFIELDD;
    spec.args = {"run",
                 "--tools-dir",
                 toolsDir().string(),
                 "--data-dir",
                 dataDir().string(),
                 "--bind",
                 "127.0.0.1",
                 "--http-port",
                 "0",
                 "--nt-port",
                 std::to_string(ntPort_),
                 "--ready-file",
                 readyFile_.string(),
                 "--stop-file",
                 stopFile_.string(),
                 "--no-mdns",
                 "--heartbeat-interval-ms",
                 "200",
                 "--backoff-initial-ms",
                 "100",
                 "--backoff-max-ms",
                 "400",
                 "--action-timeout-ms",
                 "1000",
                 "--failed-login-delay-ms",
                 "0"};
    spec.args.insert(spec.args.end(), extra.begin(), extra.end());
    spec.environment = platform::baseEnvironment();
    for (const auto& [name, value] : environment_) {
      spec.environment[name] = value;
    }
    exitCode_.reset();
    std::string error;
    hub_ = platform::ChildProcess::spawn(
        spec,
        [this](platform::OutputStream, std::string line) {
          const std::lock_guard<std::mutex> lock(logMutex_);
          hubLog_.push_back(std::move(line));
        },
        [this](int code) {
          const std::lock_guard<std::mutex> lock(logMutex_);
          exitCode_ = code;
        },
        &error);
    ASSERT_NE(hub_, nullptr) << error;
  }

  // Set for every hub started from now on.
  void setEnvironment(const std::string& name, const std::string& value) {
    environment_[name] = value;
  }

  bool hubLogContains(const std::string& text) {
    const std::lock_guard<std::mutex> lock(logMutex_);
    return std::any_of(hubLog_.begin(), hubLog_.end(), [&](const std::string& line) {
      return line.find(text) != std::string::npos;
    });
  }

  std::vector<std::string> hubLog() {
    const std::lock_guard<std::mutex> lock(logMutex_);
    return {hubLog_.begin(), hubLog_.end()};
  }

  void startHub(const std::vector<std::string>& extra = {}) {
    // freePort()'s port can be taken again before the hub gets to it, when
    // tests run in parallel. Then try another.
    for (int attempt = 0; attempt < 5; ++attempt) {
      const auto before = hubLog().size();
      spawnHub(extra);
      ASSERT_NE(hub_, nullptr);
      ASSERT_TRUE(waitUntil([&] {
        return std::filesystem::exists(readyFile_) || !hub_->running();
      })) << "hub didn't become ready";
      if (hub_->running()) {
        break;
      }
      const std::string taken = "NT4 port " + std::to_string(ntPort_) + " is already in use";
      const auto log = hubLog();
      if (std::none_of(log.begin() + static_cast<std::ptrdiff_t>(before), log.end(),
                       [&](const auto& line) { return line.find(taken) != std::string::npos; })) {
        break;
      }
    }
    ASSERT_TRUE(hub_->running()) << "hub exited during startup";
    ready_ = json::parse(util::readFile(readyFile_).value_or("{}"));
    httpPort_ = ready_["http_port"].as<int>();
    scheme_ = ready_.get_value_or<std::string>("scheme", "http");
    client_ = std::make_unique<httplib::Client>(baseUrl());
    client_->set_read_timeout(30, 0);  // like the CLI: uploads are slow on a busy machine
    secure(*client_);
  }

  // For hubs expected to refuse to start: waits for the exit code.
  std::optional<int> runHubToExit(const std::vector<std::string>& extra) {
    spawnHub(extra);
    if (!hub_) {
      return std::nullopt;
    }
    waitUntil([&] { return !hub_->running(); });
    const bool exited = !hub_->running();
    hub_.reset();
    const std::lock_guard<std::mutex> lock(logMutex_);
    return exited ? exitCode_ : std::nullopt;
  }

  // Verify the hub against exactly its certificate, like a pinned client.
  template <typename Client>
  void secure(Client& client) const {
#ifdef CPPHTTPLIB_OPENSSL_SUPPORT
    if (scheme_ == "https") {
      client.set_ca_cert_path(caFile().string());
      client.enable_server_certificate_verification(true);
    }
#else
    (void)client;
#endif
  }

  [[nodiscard]] std::string baseUrl() const {
    return scheme_ + "://127.0.0.1:" + std::to_string(httpPort_);
  }
  [[nodiscard]] std::string wsUrl() const {
    return std::string(scheme_ == "https" ? "wss" : "ws") +
           "://127.0.0.1:" + std::to_string(httpPort_) + "/api/v1/ws";
  }
  [[nodiscard]] std::filesystem::path caFile() const {
    return caFile_.empty() ? dataDir() / "tls" / "cert.pem" : caFile_;
  }
  void setCaFile(std::filesystem::path file) { caFile_ = std::move(file); }
  [[nodiscard]] const json& ready() const { return ready_; }
  [[nodiscard]] const std::string& scheme() const { return scheme_; }

  // Asks the hub to stop cleanly, and doesn't wait.
  void requestStop() { util::writeFileAtomic(stopFile_, "stop"); }

  // Asks the hub to stop cleanly and waits for it. Returns its exit code.
  std::optional<int> stopHub(std::chrono::milliseconds timeout = 20s) {
    if (!hub_) {
      return std::nullopt;
    }
    requestStop();
    waitUntil([&] { return !hub_->running(); }, timeout);
    if (hub_->running()) {
      ADD_FAILURE() << "hub didn't stop within " << timeout.count() << " ms";
    }
    hub_.reset();
    client_.reset();
    const std::lock_guard<std::mutex> lock(logMutex_);
    return exitCode_;
  }

  void killHub() {
    hub_->kill();
    waitUntil([&] { return !hub_->running(); });
    hub_.reset();
    client_.reset();
  }

  Reply request(const std::string& method, const std::string& path, const std::string& body = {},
                httplib::Headers headers = {}) {
    if (!client_) {
      ADD_FAILURE() << method << " " << path << ": the hub isn't running";
      return {};
    }
    if (!cookie_.empty()) {
      headers.emplace("Cookie", cookie_);
    }
    httplib::Result result;
    if (method == "GET") {
      result = client_->Get(path, headers);
    } else if (method == "DELETE") {
      result = client_->Delete(path, headers);
    } else if (method == "POST") {
      result = client_->Post(path, headers, body, body.empty() ? "" : "application/json");
    } else if (method == "PUT") {
      result = client_->Put(path, headers, body, "application/json");
    }
    Reply reply;
    if (!result) {
      ADD_FAILURE() << method << " " << path << " failed: " << httplib::to_string(result.error());
      return reply;
    }
    reply.status = result->status;
    reply.headers = result->headers;
    if (!result->body.empty()) {
      try {
        reply.body = json::parse(result->body);
      } catch (const std::exception&) {
        reply.body = json(result->body);
      }
    }
    return reply;
  }

  Reply get(const std::string& path) { return request("GET", path); }

  void login() {
    const auto reply =
        request("POST", "/api/v1/session",
                json::parse(std::string("{\"password\":\"") + kPassword + "\"}").to_string());
    ASSERT_EQ(reply.status, 204);
    const auto setCookie = reply.headers.find("Set-Cookie");
    ASSERT_NE(setCookie, reply.headers.end());
    cookie_ = setCookie->second.substr(0, setCookie->second.find(';'));
  }

  std::string toolState(const std::string& id) {
    const auto reply = get("/api/v1/tools/" + id);
    return reply.status == 200 ? reply.body["state"].as<std::string>()
                               : "<" + std::to_string(reply.status) + ">";
  }

  ::testing::AssertionResult waitForState(const std::string& id, const std::string& state,
                                          std::chrono::milliseconds timeout = 10s) {
    std::string last;
    if (waitUntil([&] { return (last = toolState(id)) == state; }, timeout)) {
      return ::testing::AssertionSuccess();
    }
    return ::testing::AssertionFailure() << id << " is " << last << ", expected " << state;
  }

  bool logsContain(const std::string& id, const std::string& text) {
    const auto reply = get("/api/v1/tools/" + id + "/logs?limit=10000");
    if (reply.status != 200) {
      return false;
    }
    for (const auto& line : reply.body.array_range()) {
      if (line["message"].as<std::string>().find(text) != std::string::npos) {
        return true;
      }
    }
    return false;
  }

  httplib::Client& client() { return *client_; }
  [[nodiscard]] int ntPort() const { return ntPort_; }
  [[nodiscard]] int httpPort() const { return httpPort_; }
  [[nodiscard]] bool hubRunning() const { return hub_ && hub_->running(); }
  void clearCookie() { cookie_.clear(); }
  [[nodiscard]] const std::string& cookie() const { return cookie_; }

 private:
  TempDir tmp_;
  std::unique_ptr<platform::ChildProcess> hub_;
  std::unique_ptr<httplib::Client> client_;
  std::filesystem::path readyFile_;
  std::filesystem::path stopFile_;
  int ntPort_ = 0;
  int httpPort_ = 0;
  std::string scheme_ = "http";
  std::map<std::string, std::string> environment_;
  json ready_;
  std::filesystem::path caFile_;
  std::string cookie_;
  std::mutex logMutex_;
  std::vector<std::string> hubLog_;
  std::optional<int> exitCode_;
};

}  // namespace gompeifield::testing
