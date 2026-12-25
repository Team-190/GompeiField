#pragma once

// An in-process stand-in for gompeifieldd, for testing a tool without a real
// hub: it serves the tool control channel (plain ws://) and an NT4 server,
// speaks the same messages as the hub (api/openapi.yaml, WsClientMessage /
// WsServerMessage), and records what the tool sends. Anything the tool does
// that the real hub would refuse lands in problems().
//
//   FakeHub hub({.manifest = "tools/my-tool/gompeifield-tool.toml"});
//   Tool tool(hub.environment(), {.manifest = hub.manifestPath()});
//   ... set up the tool ...
//   std::thread runner([&] { exitCode = tool.run(); });
//   ASSERT_TRUE(hub.waitForRegistration());
//   EXPECT_TRUE(hub.callAction("reset-counter")->ok);
//   hub.shutdown();
//   runner.join();
//   EXPECT_TRUE(hub.problems().empty());

#include <networktables/NetworkTableInstance.h>

#include <chrono>
#include <filesystem>
#include <jsoncons/json.hpp>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "gompeifield/sdk/environment.hpp"

namespace gompeifield::sdk::testing {

using json = jsoncons::json;
using namespace std::chrono_literals;

struct FakeHubOptions {
  std::filesystem::path manifest;
  // Tool config to send first; default: config.default.json next to the
  // manifest, or {} if there isn't one.
  std::optional<json> config{};
  // Field config; default: the hub's built-in default.
  std::optional<json> field{};
  std::chrono::milliseconds heartbeatInterval{200};
  // Defaults to a fresh temporary directory, removed with the FakeHub.
  std::filesystem::path dataDir{};
  LogLevel logLevel = LogLevel::kDebug;
};

struct ActionReply {
  bool ok = false;
  std::string message;
  json data;
};

struct Heartbeat {
  std::string status;
  std::string reason;
};

struct LogEntry {
  std::string level;
  std::string message;
  json fields;
};

class FakeHub {
 public:
  explicit FakeHub(FakeHubOptions options);
  ~FakeHub();
  FakeHub(const FakeHub&) = delete;
  FakeHub& operator=(const FakeHub&) = delete;

  // GOMPEIFIELD_* values pointing at this fake hub.
  [[nodiscard]] Environment environment() const;
  [[nodiscard]] const std::filesystem::path& manifestPath() const;
  // The NT4 server the tool connects to, for subscribing in tests.
  [[nodiscard]] nt::NetworkTableInstance nt() const;

  bool waitForRegistration(std::chrono::milliseconds timeout = 5s);
  bool waitForDisconnect(std::chrono::milliseconds timeout = 5s);
  [[nodiscard]] bool connected() const;

  // Sends a new config version (and keeps the field config).
  void setConfig(json config);
  void setField(json field);
  [[nodiscard]] std::int64_t configVersion() const;

  // nullopt if there's no answer within the timeout.
  std::optional<ActionReply> callAction(const std::string& action,
                                        json params = json(jsoncons::json_object_arg),
                                        std::chrono::milliseconds timeout = 5s);
  void shutdown(std::chrono::milliseconds deadline = 5s);

  [[nodiscard]] std::vector<Heartbeat> heartbeats() const;
  [[nodiscard]] std::vector<LogEntry> logs() const;
  bool waitForLog(const std::string& substring, std::chrono::milliseconds timeout = 5s);
  bool waitForHeartbeat(const std::string& status, std::chrono::milliseconds timeout = 5s);
  // Contract violations: what the real hub would reject or warn about.
  [[nodiscard]] std::vector<std::string> problems() const;

  struct Impl;

 private:
  std::unique_ptr<Impl> impl_;
};

// Polls `condition` until it's true or `timeout` passes.
bool waitUntil(const std::function<bool()>& condition, std::chrono::milliseconds timeout = 5s);

}  // namespace gompeifield::sdk::testing
