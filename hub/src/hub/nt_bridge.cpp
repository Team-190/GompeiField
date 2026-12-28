#include "nt_bridge.hpp"

#include <networktables/IntegerTopic.h>
#include <networktables/MultiSubscriber.h>
#include <networktables/NetworkTableInstance.h>
#include <networktables/StringTopic.h>
#include <wpi/DataLogBackgroundWriter.h>
#include <wpinet/MulticastServiceAnnouncer.h>

#include <chrono>
#include <ctime>
#include <fstream>
#include <string_view>
#include <thread>

namespace gompeifield::hub {

namespace {

constexpr std::string_view kRecordingEnd = "recording stopped";

// Waits until everything logged so far is in the file. DataLogBackgroundWriter
// can't say when it is, and drops what it hasn't written yet when it stops, so
// this logs one last record and looks for it at the end of the file.
void finishWriting(wpi::log::DataLogBackgroundWriter& log, const std::filesystem::path& file) {
  log.AppendString(log.Start("GompeiField/recording", "string"), kRecordingEnd, 0);
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  // LCOV_EXCL_BR_LINE: needs a full disk
  while (std::chrono::steady_clock::now() < deadline) {
    log.Flush();
    std::ifstream in(file, std::ios::binary);
    std::string end(kRecordingEnd.size(), '\0');
    in.seekg(-static_cast<std::streamoff>(end.size()), std::ios::end);
    in.read(end.data(), static_cast<std::streamsize>(end.size()));
    if (end == kRecordingEnd) {
      return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
}

}  // namespace

struct NtBridge::Impl {
  std::mutex mutex;
  nt::NetworkTableInstance inst = nt::NetworkTableInstance::Create();
  bool serverStarted = false;
  nt::StringPublisher hubVersion;
  nt::IntegerPublisher fieldVersion;
  std::map<std::string, std::pair<nt::StringPublisher, nt::StringPublisher>> tools;
  std::unique_ptr<wpi::log::DataLogBackgroundWriter> log;
  NT_DataLogger logger = 0;
  NT_ConnectionDataLogger connectionLogger = 0;
  std::optional<std::filesystem::path> recording;
  // The server only passes remote values to the local instance (and so to
  // the data logger) for topics something local subscribes to.
  std::unique_ptr<nt::MultiSubscriber> recordAll;
  std::unique_ptr<wpi::MulticastServiceAnnouncer> announcer;

  ~Impl() {
    if (announcer) {
      announcer->Stop();  // LCOV_EXCL_LINE: needs an announced hub
    }
    if (logger != 0) {
      // LCOV_EXCL_START: run() stops it first
      nt::NetworkTableInstance::StopEntryDataLog(logger);
      nt::NetworkTableInstance::StopConnectionDataLog(connectionLogger);
      // LCOV_EXCL_STOP
    }
    if (log) {
      log->Stop();  // LCOV_EXCL_LINE: run() stops it first
    }
    recordAll.reset();
    tools.clear();
    hubVersion = {};
    fieldVersion = {};
    if (serverStarted) {
      inst.StopServer();  // LCOV_EXCL_LINE: run() stops it first
    }
    nt::NetworkTableInstance::Destroy(inst);
  }
};

NtBridge::NtBridge() : impl_(std::make_unique<Impl>()) {}
NtBridge::~NtBridge() = default;

void NtBridge::startServer(const std::string& bindAddress, int port,
                           const std::filesystem::path& persistFile) {
  const std::lock_guard<std::mutex> lock(impl_->mutex);
  // NT3 is off (port 0): GompeiField clients all speak NT4.
  impl_->inst.StartServer(persistFile.string(), bindAddress.c_str(), 0,
                          static_cast<unsigned int>(port));
  impl_->serverStarted = true;
}

void NtBridge::stopServer() {
  const std::lock_guard<std::mutex> lock(impl_->mutex);
  // LCOV_EXCL_BR_LINE: the hub starts it first
  if (impl_->serverStarted) {
    impl_->inst.StopServer();
    impl_->serverStarted = false;
  }
}

void NtBridge::publishHubVersion(const std::string& version) {
  const std::lock_guard<std::mutex> lock(impl_->mutex);
  // LCOV_EXCL_BR_LINE: the hub calls this once
  if (!impl_->hubVersion) {
    impl_->hubVersion = impl_->inst.GetStringTopic("/GompeiField/hub/version").Publish();
  }
  impl_->hubVersion.Set(version);
}

void NtBridge::publishFieldVersion(std::int64_t version) {
  const std::lock_guard<std::mutex> lock(impl_->mutex);
  if (!impl_->fieldVersion) {
    impl_->fieldVersion = impl_->inst.GetIntegerTopic("/GompeiField/hub/field/version").Publish();
  }
  impl_->fieldVersion.Set(version);
}

void NtBridge::publishToolState(const std::string& toolId, const std::string& state,
                                const std::string& reason) {
  const std::lock_guard<std::mutex> lock(impl_->mutex);
  auto it = impl_->tools.find(toolId);
  if (it == impl_->tools.end()) {
    const std::string base = "/GompeiField/hub/tools/" + toolId + "/";
    it = impl_->tools
             .emplace(toolId, std::make_pair(impl_->inst.GetStringTopic(base + "state").Publish(),
                                             impl_->inst.GetStringTopic(base + "reason").Publish()))
             .first;
  }
  it->second.first.Set(state);
  it->second.second.Set(reason);
}

std::optional<std::filesystem::path> NtBridge::startRecording(const std::filesystem::path& dir,
                                                              std::string* error) {
  const std::lock_guard<std::mutex> lock(impl_->mutex);
  if (impl_->recording) {
    // LCOV_EXCL_BR_LINE: the hub always asks why
    if (error != nullptr) {
      *error = "already recording to " + impl_->recording->filename().string();
    }
    return std::nullopt;
  }
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  std::tm utc{};
#ifdef _WIN32
  gmtime_s(&utc, &now);
#else
  gmtime_r(&now, &utc);
#endif
  char name[64];
  std::strftime(name, sizeof(name), "gompeifield_%Y%m%d_%H%M%S.wpilog", &utc);
  impl_->log = std::make_unique<wpi::log::DataLogBackgroundWriter>(dir.string(), name, 0.25,
                                                                   "GompeiField hub");
  nt::PubSubOptions all;
  all.sendAll = true;
  impl_->recordAll = std::make_unique<nt::MultiSubscriber>(
      impl_->inst, std::span<const std::string_view>{{std::string_view("/GompeiField/")}}, all);
  impl_->logger = impl_->inst.StartEntryDataLog(*impl_->log, "/GompeiField/", "NT:/GompeiField/");
  impl_->connectionLogger = impl_->inst.StartConnectionDataLog(*impl_->log, "NTConnection");
  impl_->recording = dir / name;
  return impl_->recording;
}

std::optional<std::filesystem::path> NtBridge::stopRecording() {
  const std::lock_guard<std::mutex> lock(impl_->mutex);
  auto file = impl_->recording;
  if (impl_->logger != 0) {
    nt::NetworkTableInstance::StopEntryDataLog(impl_->logger);
    nt::NetworkTableInstance::StopConnectionDataLog(impl_->connectionLogger);
    impl_->logger = 0;
    impl_->connectionLogger = 0;
  }
  if (impl_->log) {
    finishWriting(*impl_->log, *file);
    impl_->log->Stop();
    impl_->log.reset();
  }
  impl_->recordAll.reset();
  impl_->recording.reset();
  return file;
}

std::optional<std::filesystem::path> NtBridge::recordingFile() const {
  const std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->recording;
}

// LCOV_EXCL_START: would announce the test hub on the real network
bool NtBridge::announce(const std::string& name, int httpPort,
                        const std::vector<std::pair<std::string, std::string>>& txt) {
  const std::lock_guard<std::mutex> lock(impl_->mutex);
  impl_->announcer =
      std::make_unique<wpi::MulticastServiceAnnouncer>(name, "_gompeifield._tcp", httpPort, txt);
  if (!impl_->announcer->HasImplementation()) {
    impl_->announcer.reset();
    return false;
  }
  impl_->announcer->Start();
  return true;
}
// LCOV_EXCL_STOP

}  // namespace gompeifield::hub
