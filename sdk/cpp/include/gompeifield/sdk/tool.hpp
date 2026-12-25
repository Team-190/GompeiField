#pragma once

// The tool side of the GompeiField contract (docs/TOOL-SDK.md):
//
//   auto tool = gompeifield::sdk::Tool::fromEnv();
//   auto counter = tool.nt().publishInt("counter");
//   tool.onConfigure([&](const json& config, const json& field) { ... });
//   tool.action("reset-counter", [&](const json&) { return ActionResult::success(); });
//   tool.every(100ms, [&] { counter.Set(++n); });
//   return tool.run();
//
// Threading: every callback (configure, actions, periodic work, shutdown)
// runs on one SDK worker thread, one at a time, so a tool's own state needs
// no locks as long as only callbacks touch it. Periodic work starts after the
// first configure and stops when shutdown begins. A slow callback delays the
// others, so hand long work to your own thread.

#include <chrono>
#include <filesystem>
#include <functional>
#include <jsoncons/json.hpp>
#include <memory>
#include <string>
#include <string_view>

#include "gompeifield/sdk/environment.hpp"
#include "gompeifield/sdk/errors.hpp"
#include "gompeifield/sdk/nt.hpp"

namespace gompeifield::sdk {

using json = jsoncons::json;

inline constexpr const char* kSdkVersion = "1";  // contract major version

enum class Health { kOk, kDegraded, kError };

struct ActionResult {
  bool ok = true;
  std::string message;
  json data = json(jsoncons::json_object_arg);

  static ActionResult success(std::string message = {},
                              json data = json(jsoncons::json_object_arg)) {
    return {true, std::move(message), std::move(data)};
  }
  static ActionResult failure(std::string message) { return {false, std::move(message), {}}; }
};

// Structured logs, shown in the dashboard and stored by the hub. Before the
// hub accepts the registration they're held and sent right after it does.
class Logger {
 public:
  virtual ~Logger() = default;
  virtual void log(LogLevel level, std::string_view message, json fields = json::null()) = 0;
  void debug(std::string_view message, json fields = json::null()) {
    log(LogLevel::kDebug, message, std::move(fields));
  }
  void info(std::string_view message, json fields = json::null()) {
    log(LogLevel::kInfo, message, std::move(fields));
  }
  void warn(std::string_view message, json fields = json::null()) {
    log(LogLevel::kWarn, message, std::move(fields));
  }
  void error(std::string_view message, json fields = json::null()) {
    log(LogLevel::kError, message, std::move(fields));
  }
};

struct ToolOptions {
  // The hub starts each tool in its install directory, next to its manifest.
  std::filesystem::path manifest = "gompeifield-tool.toml";
  std::chrono::milliseconds registerTimeout{10'000};
};

class Tool {
 public:
  // Periodic work from every(); change its period from any thread.
  class Periodic {
   public:
    struct State;
    Periodic() = default;
    explicit Periodic(std::shared_ptr<State> state) : state_(std::move(state)) {}
    void setPeriod(std::chrono::nanoseconds period);

   private:
    std::shared_ptr<State> state_;
  };

  // Throws SdkError if the environment or manifest is wrong.
  explicit Tool(Environment environment, ToolOptions options = {});
  static Tool fromEnv(ToolOptions options = {});

  Tool(Tool&&) noexcept;
  Tool& operator=(Tool&&) noexcept;
  Tool(const Tool&) = delete;
  Tool& operator=(const Tool&) = delete;
  ~Tool();

  [[nodiscard]] const Environment& environment() const;
  [[nodiscard]] const std::filesystem::path& dataDir() const;
  Nt& nt();
  Logger& log();

  // Called with the validated tool config and the field config, first after
  // registering and again on every change. Throw ConfigError to exit 78.
  void onConfigure(std::function<void(const json& config, const json& field)> handler);
  // Last callback before run() returns, on a hub shutdown or requestStop().
  void onShutdown(std::function<void()> handler);
  // Handler for an [[actions]] id from the manifest (SdkError otherwise). An
  // exception it throws becomes ActionResult::failure(what()).
  void action(std::string id, std::function<ActionResult(const json& params)> handler);
  Periodic every(std::chrono::nanoseconds period, std::function<void()> work);

  // Reported with every heartbeat until changed.
  void setHealth(Health health, std::string reason = {});

  // Ends run() with `exitCode`, from any thread (callbacks included).
  void requestStop(int exitCode = kExitOk);
  [[nodiscard]] bool stopping() const;

  // Connects, registers, then serves the hub until shutdown. Returns the
  // process exit code: kExitOk after a shutdown, kExitConfigError after a
  // ConfigError, kExitFailure if the hub can't be reached, rejects the tool,
  // or goes away, or a callback throws.
  int run();

  struct Impl;

 private:
  std::unique_ptr<Impl> impl_;
};

}  // namespace gompeifield::sdk
