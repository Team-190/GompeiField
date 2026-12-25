#pragma once

// The running hub: supervises the installed tools and serves the control API
// (HTTP/JSON + WebSocket), the NT4 server, the recorder and mDNS.
// See docs/ARCHITECTURE.md.

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace gompeifield::hub {

struct HubOptions {
  // Scanned in order; a tool id may appear in only one of them. A dir that
  // doesn't exist is skipped with a note (the operator may not have made it).
  std::vector<std::filesystem::path> toolsDirs{"tools"};
  std::filesystem::path dataDir = "gompeifield-data";
  std::string bindAddress = "0.0.0.0";
  int httpPort = 5800;  // 0 picks a free port (see readyFile)
  int ntPort = 5810;
  // Written once the hub is serving: {"http_port":..,"nt_port":..,"pid":..}.
  // Removed on exit. Lets tests and service managers wait for readiness.
  std::filesystem::path readyFile;
  // The hub stops cleanly once this file exists (checked every 100 ms). Used
  // by tests and scripts on platforms without a convenient signal.
  std::filesystem::path stopFile;
  // HTTPS (on by default when built with GOMPEIFIELD_TLS). With no cert/key
  // given, uses or makes <data-dir>/tls/cert.pem and key.pem.
  bool tls = true;
  std::filesystem::path tlsCert;
  std::filesystem::path tlsKey;
  bool mdns = true;
  bool autostart = true;

  // Installed tool bundles (.gftool). Empty: <data-dir>/bundles. A bundle
  // overrides a tool of the same id in toolsDirs.
  std::filesystem::path bundlesDir;
  std::uint64_t maxBundleBytes = 512ULL << 20U;
  // After an upgrade, how long the new version must stay up before the hub
  // stops watching it. It is rolled back if it crashes, exits with code 78
  // or never registers in that time.
  std::chrono::milliseconds probation{30'000};

  // The Python that runs tools with run.runtime = "python", and the folders
  // added to their import path (the SDK and its packages, when they aren't
  // installed into that Python). Empty: such tools can't start.
  std::filesystem::path python;
  std::vector<std::filesystem::path> pythonPath;

  // Tuning, mainly so integration tests run in seconds. Empty = default.
  std::chrono::milliseconds heartbeatInterval{1000};
  std::optional<std::chrono::milliseconds> backoffInitial;
  std::optional<std::chrono::milliseconds> backoffMax;
  std::chrono::milliseconds actionTimeout{10'000};
  std::chrono::milliseconds failedLoginDelay{1000};

  // Service manager hooks (systemd notify, the Windows service control
  // manager), called on the hub's thread: once serving, and when it starts
  // stopping.
  std::function<void()> onReady;
  std::function<void()> onStopping;
};

class Hub {
 public:
  explicit Hub(HubOptions options);
  ~Hub();
  Hub(const Hub&) = delete;
  Hub& operator=(const Hub&) = delete;

  // Runs until requestStop(). Returns the process exit code: 0 after a clean
  // stop, 1 if the hub couldn't start (bad dirs, ports in use).
  int run();

  // Safe to call from a signal handler or another thread.
  void requestStop() noexcept;

  struct Impl;

 private:
  std::unique_ptr<Impl> impl_;
};

}  // namespace gompeifield::hub
