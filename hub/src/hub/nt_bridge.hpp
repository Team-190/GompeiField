#pragma once

// WPILib pieces of the hub: the NT4 server, hub-owned topics, the WPILOG
// recorder and the mDNS announcement. Thread-safe.

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace gompeifield::hub {

class NtBridge {
 public:
  NtBridge();
  ~NtBridge();
  NtBridge(const NtBridge&) = delete;
  NtBridge& operator=(const NtBridge&) = delete;

  void startServer(const std::string& bindAddress, int port,
                   const std::filesystem::path& persistFile);
  void stopServer();

  // /GompeiField/hub/version, /GompeiField/hub/field/version,
  // /GompeiField/hub/tools/<id>/state and .../reason.
  void publishHubVersion(const std::string& version);
  void publishFieldVersion(std::int64_t version);
  void publishToolState(const std::string& toolId, const std::string& state,
                        const std::string& reason);

  // Records every topic under /GompeiField/ to <dir>/gompeifield_<utc>.wpilog.
  // Returns the file name, or nullopt (with `error`) if already recording.
  std::optional<std::filesystem::path> startRecording(const std::filesystem::path& dir,
                                                      std::string* error);
  // Returns the file that was being written, if any.
  std::optional<std::filesystem::path> stopRecording();
  [[nodiscard]] std::optional<std::filesystem::path> recordingFile() const;

  // _gompeifield._tcp on the HTTP port. Returns false if this platform has
  // no mDNS implementation available (e.g. no Avahi daemon on Linux).
  bool announce(const std::string& name, int httpPort,
                const std::vector<std::pair<std::string, std::string>>& txt);

  struct Impl;

 private:
  std::unique_ptr<Impl> impl_;
};

}  // namespace gompeifield::hub
