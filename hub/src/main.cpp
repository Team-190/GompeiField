// gompeifieldd: the GompeiField hub.

#include <atomic>
#include <charconv>
#include <csignal>
#include <cstdio>
#include <exception>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <cstddef>
#include <cstdlib>
#include <cstring>
#endif

#include "gompeifield/hub/auth.hpp"
#include "gompeifield/hub/hub.hpp"
#include "gompeifield/hub/hub_config.hpp"
#include "gompeifield/manifest/manifest.hpp"
#ifdef GOMPEIFIELD_HAS_TLS
#include "gompeifield/tls/certificate.hpp"
#include "gompeifield/util/files.hpp"
#endif
#include "gompeifield/version.hpp"
#include "system_paths.hpp"

namespace {

constexpr int kExitOk = 0;
constexpr int kExitInvalid = 1;
constexpr int kExitUsage = 2;

void printUsage(std::FILE* out) {
  std::fputs(
      "usage: gompeifieldd run [options]\n"
#ifdef _WIN32
      "       gompeifieldd service [options]   (started by the service control manager)\n"
#endif
      "       gompeifieldd set-password [--config <file> | --data-dir <dir>]   (reads stdin)\n"
      "       gompeifieldd tls-fingerprint [--config <file> | --data-dir <dir>]\n"
      "       gompeifieldd --validate-manifest <gompeifield-tool.toml>...\n"
      "       gompeifieldd --version\n"
      "\n"
      "set-password and tls-fingerprint use the installed hub's config file when\n"
      "given neither option.\n"
      "\n"
      "run options:\n"
      "  --config <file>        hub config file (TOML); the options below override it\n"
      "  --tools-dir <dir>      installed tools, one directory each (default: tools);\n"
      "                         repeat it for more than one\n"
      "  --data-dir <dir>       configs, logs, recordings, auth (default: gompeifield-data)\n"
      "  --bind <address>       address for the control API and NT4 (default: 0.0.0.0)\n"
      "  --http-port <port>     control API port; 0 picks a free one (default: 5800)\n"
      "  --nt-port <port>       NT4 server port (default: 5810)\n"
      "  --ready-file <file>    write {\"http_port\",\"nt_port\",\"pid\"} here once serving\n"
      "  --stop-file <file>     stop cleanly once this file exists\n"
      "  --no-tls               serve plain HTTP instead of HTTPS\n"
      "  --tls-cert <file>      PEM certificate to use (default: <data-dir>/tls/cert.pem,\n"
      "  --tls-key <file>       and its key; made self-signed on first start)\n"
      "  --no-mdns              don't announce _gompeifield._tcp\n"
      "  --no-autostart         don't start tools when the hub starts\n"
      "  --bundles-dir <dir>    installed tool bundles (default: <data-dir>/bundles)\n"
      "  --python <exe>         the Python that runs tools with runtime = \"python\"\n"
      "  --python-path <dir>    added to those tools' import path; repeat it for more\n"
      "\n"
      "test tuning (milliseconds):\n"
      "  --heartbeat-interval-ms <n>  --backoff-initial-ms <n>  --backoff-max-ms <n>\n"
      "  --action-timeout-ms <n>      --failed-login-delay-ms <n>  --probation-ms <n>\n"
      "  --max-bundle-bytes <n>\n",
      out);
}

int validateManifests(const std::vector<std::string_view>& paths) {
  const gompeifield::manifest::ManifestLoader loader;
  bool allOk = true;
  for (const auto path : paths) {
    const auto result = loader.loadFile(std::string(path));
    if (result.ok()) {
      std::printf("%.*s: ok (%s %s)\n", static_cast<int>(path.size()), path.data(),
                  result.manifest->id.c_str(), result.manifest->version.c_str());
    } else {
      allOk = false;
      std::fputs(result.describe(path).c_str(), stderr);
    }
  }
  return allOk ? kExitOk : kExitInvalid;
}

std::optional<long long> parseNumber(std::string_view text, long long min, long long max) {
  long long value = 0;
  const auto* end = text.data() + text.size();
  const auto [ptr, ec] = std::from_chars(text.data(), end, value);
  if (ec != std::errc() || ptr != end || value < min || value > max) {
    return std::nullopt;
  }
  return value;
}

// Walks "--flag value" pairs. Prints an error and returns false on bad input.
class Args {
 public:
  Args(std::vector<std::string_view> args) : args_(std::move(args)) {}

  // The value after the last `flag`, or empty.
  [[nodiscard]] std::string find(std::string_view flag) const {
    std::string found;
    for (std::size_t i = 0; i + 1 < args_.size(); ++i) {
      if (args_[i] == flag) {
        found = std::string(args_[i + 1]);
      }
    }
    return found;
  }

  bool next(std::string_view& flag) {
    if (pos_ >= args_.size()) {
      return false;
    }
    flag = args_[pos_++];
    return true;
  }
  bool value(std::string_view flag, std::string& out) {
    if (pos_ >= args_.size()) {
      std::fprintf(stderr, "gompeifieldd: %.*s needs a value\n", static_cast<int>(flag.size()),
                   flag.data());
      return false;
    }
    out = std::string(args_[pos_++]);
    return true;
  }
  bool number(std::string_view flag, long long min, long long max, long long& out) {
    std::string text;
    if (!value(flag, text)) {
      return false;
    }
    const auto parsed = parseNumber(text, min, max);
    if (!parsed) {
      std::fprintf(stderr, "gompeifieldd: %.*s must be a number from %lld to %lld\n",
                   static_cast<int>(flag.size()), flag.data(), min, max);
      return false;
    }
    out = *parsed;
    return true;
  }

 private:
  std::vector<std::string_view> args_;
  std::size_t pos_ = 0;
};

std::atomic<gompeifield::hub::Hub*> g_hub{nullptr};

#ifdef _WIN32
BOOL WINAPI consoleHandler(DWORD type) {
  auto* hub = g_hub.load();
  if (hub != nullptr && (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT ||
                         type == CTRL_CLOSE_EVENT || type == CTRL_SHUTDOWN_EVENT)) {
    hub->requestStop();
    return TRUE;
  }
  return FALSE;
}
#else
extern "C" void onSignal(int) {
  // LCOV_EXCL_BR_LINE: a race with the hub starting or stopping
  if (auto* hub = g_hub.load()) {
    hub->requestStop();
  }
}

// systemd's readiness protocol (Type=notify): one datagram to $NOTIFY_SOCKET.
// The variable is read once and removed, so tools don't inherit it.
class SystemdNotifier {
 public:
  SystemdNotifier() {
    // NOLINTNEXTLINE(concurrency-mt-unsafe): before any thread starts
    if (const char* path = std::getenv("NOTIFY_SOCKET")) {
      socket_ = path;
      ::unsetenv("NOTIFY_SOCKET");  // NOLINT(concurrency-mt-unsafe)
    }
  }
  void send(const std::string& message) const {
    if (socket_.empty()) {
      return;
    }
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::string path = socket_;
    if (path[0] == '@') {
      path[0] = '\0';  // abstract socket
    }
    if (path.size() >= sizeof(addr.sun_path)) {
      return;
    }
    std::memcpy(addr.sun_path, path.data(), path.size());
    const int fd = ::socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
      return;  // LCOV_EXCL_LINE: only fails out of file descriptors
    }
    ::sendto(fd, message.data(), message.size(), MSG_NOSIGNAL, reinterpret_cast<sockaddr*>(&addr),
             static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + path.size()));
    ::close(fd);
  }

 private:
  std::string socket_;
};
#endif

// Fills `options` from --config (if any), then the other flags, which win.
// Returns kExitOk, or kExitUsage after printing the problem.
int parseRunOptions(Args& args, gompeifield::hub::HubOptions& options, std::string_view command) {
  if (const auto config = args.find("--config"); !config.empty()) {
    if (const auto error = gompeifield::hub::loadHubConfig(config, options)) {
      std::fprintf(stderr, "gompeifieldd: %s\n", error->c_str());
      return kExitUsage;
    }
  }
  bool toolsDirsFromFlags = false;
  bool pythonPathFromFlags = false;
  std::string_view flag;
  while (args.next(flag)) {
    std::string text;
    long long n = 0;
    bool ok = true;
    if (flag == "--config") {
      ok = args.value(flag, text);  // read above
    } else if (flag == "--tools-dir") {
      ok = args.value(flag, text);
      if (!toolsDirsFromFlags) {
        options.toolsDirs.clear();
        toolsDirsFromFlags = true;
      }
      options.toolsDirs.emplace_back(text);
    } else if (flag == "--data-dir") {
      ok = args.value(flag, text);
      options.dataDir = text;
    } else if (flag == "--bind") {
      ok = args.value(flag, options.bindAddress);
    } else if (flag == "--http-port") {
      ok = args.number(flag, 0, 65535, n);
      options.httpPort = static_cast<int>(n);
    } else if (flag == "--nt-port") {
      ok = args.number(flag, 1, 65535, n);
      options.ntPort = static_cast<int>(n);
    } else if (flag == "--ready-file") {
      ok = args.value(flag, text);
      options.readyFile = text;
    } else if (flag == "--stop-file") {
      ok = args.value(flag, text);
      options.stopFile = text;
    } else if (flag == "--no-tls") {
      options.tls = false;
    } else if (flag == "--python") {
      ok = args.value(flag, text);
      options.python = text;
    } else if (flag == "--python-path") {
      ok = args.value(flag, text);
      if (!pythonPathFromFlags) {
        options.pythonPath.clear();
        pythonPathFromFlags = true;
      }
      options.pythonPath.emplace_back(text);
    } else if (flag == "--bundles-dir") {
      ok = args.value(flag, text);
      options.bundlesDir = text;
    } else if (flag == "--max-bundle-bytes") {
      ok = args.number(flag, 1, 1LL << 40, n);
      options.maxBundleBytes = static_cast<std::uint64_t>(n);
    } else if (flag == "--probation-ms") {
      ok = args.number(flag, 0, 3'600'000, n);
      options.probation = std::chrono::milliseconds(n);
    } else if (flag == "--tls-cert") {
      ok = args.value(flag, text);
      options.tlsCert = text;
    } else if (flag == "--tls-key") {
      ok = args.value(flag, text);
      options.tlsKey = text;
    } else if (flag == "--no-mdns") {
      options.mdns = false;
    } else if (flag == "--no-autostart") {
      options.autostart = false;
    } else if (flag == "--heartbeat-interval-ms") {
      ok = args.number(flag, 50, 60'000, n);
      options.heartbeatInterval = std::chrono::milliseconds(n);
    } else if (flag == "--backoff-initial-ms") {
      ok = args.number(flag, 1, 3'600'000, n);
      options.backoffInitial = std::chrono::milliseconds(n);
    } else if (flag == "--backoff-max-ms") {
      ok = args.number(flag, 1, 3'600'000, n);
      options.backoffMax = std::chrono::milliseconds(n);
    } else if (flag == "--action-timeout-ms") {
      ok = args.number(flag, 1, 600'000, n);
      options.actionTimeout = std::chrono::milliseconds(n);
    } else if (flag == "--failed-login-delay-ms") {
      ok = args.number(flag, 0, 60'000, n);
      options.failedLoginDelay = std::chrono::milliseconds(n);
    } else {
      std::fprintf(stderr, "gompeifieldd %.*s: unknown option '%.*s'\n",
                   static_cast<int>(command.size()), command.data(), static_cast<int>(flag.size()),
                   flag.data());
      ok = false;
    }
    if (!ok) {
      printUsage(stderr);
      return kExitUsage;
    }
  }

  if (options.tlsCert.empty() != options.tlsKey.empty()) {
    std::fputs("gompeifieldd: tls_cert and tls_key (--tls-cert, --tls-key) go together\n", stderr);
    return kExitUsage;
  }
  return kExitOk;
}

int runHub(Args& args) {
  gompeifield::hub::HubOptions options;
  if (const int code = parseRunOptions(args, options, "run"); code != kExitOk) {
    return code;
  }
#ifndef _WIN32
  const SystemdNotifier notifier;
  options.onReady = [&notifier] {
    notifier.send("READY=1\nMAINPID=" + std::to_string(::getpid()) + "\n");
  };
  options.onStopping = [&notifier] { notifier.send("STOPPING=1\n"); };
#endif
  gompeifield::hub::Hub hub(std::move(options));
  g_hub = &hub;
#ifdef _WIN32
  SetConsoleCtrlHandler(consoleHandler, TRUE);
#else
  struct sigaction action{};
  action.sa_handler = onSignal;
  sigemptyset(&action.sa_mask);
  sigaction(SIGINT, &action, nullptr);
  sigaction(SIGTERM, &action, nullptr);
  std::signal(SIGPIPE, SIG_IGN);
#endif
  const int code = hub.run();
  g_hub = nullptr;
  return code;
}

#ifdef _WIN32
// Running under the Windows service control manager. The MSI registers the
// service as `gompeifieldd.exe service --config <install>\etc\gompeifieldd.toml`.
// There's no console, so the hub's own log goes to <data-dir>\hub.log (tools'
// logs are in the data dir as usual).
constexpr wchar_t kServiceName[] = L"gompeifieldd";

struct ServiceState {
  std::vector<std::string> args;
  SERVICE_STATUS_HANDLE handle = nullptr;
  SERVICE_STATUS status{};
  int exitCode = kExitOk;
};
ServiceState g_service;

void setServiceStatus(DWORD state, DWORD waitHintMs = 0) {
  g_service.status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
  g_service.status.dwCurrentState = state;
  g_service.status.dwControlsAccepted =
      state == SERVICE_RUNNING ? (SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN) : 0;
  g_service.status.dwWaitHint = waitHintMs;
  if (state == SERVICE_STOPPED && g_service.exitCode != kExitOk) {
    g_service.status.dwWin32ExitCode = ERROR_SERVICE_SPECIFIC_ERROR;
    g_service.status.dwServiceSpecificExitCode = static_cast<DWORD>(g_service.exitCode);
  }
  if (state == SERVICE_START_PENDING || state == SERVICE_STOP_PENDING) {
    ++g_service.status.dwCheckPoint;
  } else {
    g_service.status.dwCheckPoint = 0;
  }
  SetServiceStatus(g_service.handle, &g_service.status);
}

DWORD WINAPI serviceControl(DWORD control, DWORD /*type*/, LPVOID /*data*/, LPVOID /*context*/) {
  switch (control) {
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN:
      setServiceStatus(SERVICE_STOP_PENDING, 30'000);
      if (auto* hub = g_hub.load()) {
        hub->requestStop();
      }
      return NO_ERROR;
    case SERVICE_CONTROL_INTERROGATE:
      return NO_ERROR;
    default:
      return ERROR_CALL_NOT_IMPLEMENTED;
  }
}

void WINAPI serviceMain(DWORD /*argc*/, LPWSTR* /*argv*/) {
  g_service.handle = RegisterServiceCtrlHandlerExW(kServiceName, serviceControl, nullptr);
  if (g_service.handle == nullptr) {
    return;
  }
  setServiceStatus(SERVICE_START_PENDING, 30'000);

  gompeifield::hub::HubOptions options;
  Args args({g_service.args.begin(), g_service.args.end()});
  g_service.exitCode = parseRunOptions(args, options, "service");
  if (g_service.exitCode == kExitOk) {
    std::error_code ec;
    std::filesystem::create_directories(options.dataDir, ec);
    const auto logFile = (options.dataDir / "hub.log").string();
    std::FILE* reopened = std::freopen(logFile.c_str(), "a", stderr);
    (void)reopened;
    options.onReady = [] { setServiceStatus(SERVICE_RUNNING); };
    options.onStopping = [] { setServiceStatus(SERVICE_STOP_PENDING, 30'000); };
    try {
      gompeifield::hub::Hub hub(std::move(options));
      g_hub = &hub;
      g_service.exitCode = hub.run();
      g_hub = nullptr;
    } catch (const std::exception& e) {
      std::fprintf(stderr, "gompeifieldd: %s\n", e.what());
      g_service.exitCode = kExitInvalid;
    }
  }
  setServiceStatus(SERVICE_STOPPED);
}

int runService(const std::vector<std::string_view>& args) {
  g_service.args.assign(args.begin(), args.end());
  SERVICE_TABLE_ENTRYW table[] = {{const_cast<LPWSTR>(kServiceName), serviceMain},
                                  {nullptr, nullptr}};
  if (!StartServiceCtrlDispatcherW(table)) {
    std::fputs(
        "gompeifieldd service: not started by the service control manager "
        "(use `gompeifieldd run` from a console)\n",
        stderr);
    return kExitUsage;
  }
  return g_service.exitCode;
}
#endif

// --config <file> or --data-dir <dir> -> the data dir. With neither, the
// installed hub's config, else ./gompeifield-data.
std::optional<std::filesystem::path> dataDirFrom(std::string_view command, Args& args,
                                                 long long* iterations = nullptr) {
  std::string dataDir;
  std::string config;
  std::string_view flag;
  while (args.next(flag)) {
    bool ok = true;
    if (flag == "--data-dir") {
      ok = args.value(flag, dataDir);
    } else if (flag == "--config") {
      ok = args.value(flag, config);
    } else if (iterations != nullptr && flag == "--iterations") {  // for tests; lower is weaker
      ok = args.number(flag, 1, 10'000'000, *iterations);
    } else {
      std::fprintf(stderr, "gompeifieldd %.*s: unknown option '%.*s'\n",
                   static_cast<int>(command.size()), command.data(), static_cast<int>(flag.size()),
                   flag.data());
      ok = false;
    }
    if (!ok) {
      return std::nullopt;
    }
  }
  if (!dataDir.empty()) {
    return std::filesystem::path(dataDir);
  }
  if (config.empty()) {
    config = gompeifield::installedConfig().string();
  }
  if (config.empty()) {
    return std::filesystem::path("gompeifield-data");
  }
  gompeifield::hub::HubOptions options;
  if (const auto error = gompeifield::hub::loadHubConfig(config, options)) {
    std::fprintf(stderr, "gompeifieldd: %s\n", error->c_str());
    return std::nullopt;
  }
  return options.dataDir;
}

int setPassword(Args& args) {
  long long iterations = gompeifield::hub::kDefaultPasswordIterations;
  const auto dataDir = dataDirFrom("set-password", args, &iterations);
  if (!dataDir) {
    return kExitUsage;
  }
  std::string password;
  if (!std::getline(std::cin, password)) {
    password.clear();
  }
  if (!password.empty() && password.back() == '\r') {
    password.pop_back();
  }
  if (password.size() < 8) {
    std::fputs("gompeifieldd set-password: the password must be at least 8 characters\n", stderr);
    return kExitInvalid;
  }
  std::string error;
  const auto file = *dataDir / "auth.json";
  if (!gompeifield::hub::writePasswordFile(file, password, static_cast<std::uint32_t>(iterations),
                                           &error)) {
    std::fprintf(stderr, "gompeifieldd set-password: %s\n", error.c_str());
    return kExitInvalid;
  }
#ifndef _WIN32
  // Run as root for an installed hub: hand the file to the data dir's owner
  // (the service user), or the hub couldn't read it.
  struct stat dirInfo{};
  // LCOV_EXCL_START: only does anything for root, and the tests may not be
  if (::geteuid() == 0 && ::stat(dataDir->c_str(), &dirInfo) == 0 && dirInfo.st_uid != 0 &&
      ::chown(file.c_str(), dirInfo.st_uid, dirInfo.st_gid) != 0) {
    std::fprintf(stderr, "gompeifieldd set-password: can't give %s to the hub's user\n",
                 file.c_str());
    return kExitInvalid;
  }
  // LCOV_EXCL_STOP
#endif
  std::printf("field password saved to %s\n", file.string().c_str());
  return kExitOk;
}

int tlsFingerprint(Args& args) {
  const auto dataDir = dataDirFrom("tls-fingerprint", args);
  if (!dataDir) {
    return kExitUsage;
  }
#ifdef GOMPEIFIELD_HAS_TLS
  const auto cert = *dataDir / "tls" / "cert.pem";
  const auto pem = gompeifield::util::readFile(cert);
  const auto fingerprint = pem ? gompeifield::tls::fingerprintSha256(*pem) : std::string();
  if (fingerprint.empty()) {
    std::fprintf(stderr,
                 "gompeifieldd: no certificate at %s yet (the hub makes one on first start)\n",
                 cert.string().c_str());
    return kExitInvalid;
  }
  std::printf("%s\n", fingerprint.c_str());
  return kExitOk;
#else
  std::fputs("gompeifieldd: built without TLS\n", stderr);
  return kExitInvalid;
#endif
}

}  // namespace

int main(int argc, char** argv) {
  const std::vector<std::string_view> args(argv + 1, argv + argc);
  if (args.empty() || args[0] == "-h" || args[0] == "--help") {
    printUsage(args.empty() ? stderr : stdout);
    return args.empty() ? kExitUsage : kExitOk;
  }

  try {
    if (args[0] == "--version") {
      std::printf("gompeifieldd %s (tool contract:", gompeifield::kVersion);
      for (const char* sdk : gompeifield::kSupportedSdkVersions) {
        std::printf(" %s", sdk);
      }
      std::printf(")\n");
      return kExitOk;
    }
    if (args[0] == "--validate-manifest") {
      if (args.size() < 2) {
        printUsage(stderr);
        return kExitUsage;
      }
      return validateManifests({args.begin() + 1, args.end()});
    }
    if (args[0] == "run") {
      Args rest({args.begin() + 1, args.end()});
      return runHub(rest);
    }
#ifdef _WIN32
    if (args[0] == "service") {
      return runService({args.begin() + 1, args.end()});
    }
#endif
    if (args[0] == "tls-fingerprint") {
      Args rest({args.begin() + 1, args.end()});
      return tlsFingerprint(rest);
    }
    if (args[0] == "set-password") {
      Args rest({args.begin() + 1, args.end()});
      return setPassword(rest);
    }
    // LCOV_EXCL_START: a safety net, nothing above is known to throw
  } catch (const std::exception& e) {
    std::fprintf(stderr, "gompeifieldd: %s\n", e.what());
    return kExitInvalid;
  }
  // LCOV_EXCL_STOP

  std::fprintf(stderr, "gompeifieldd: unknown command '%.*s'\n", static_cast<int>(args[0].size()),
               args[0].data());
  printUsage(stderr);
  return kExitUsage;
}
