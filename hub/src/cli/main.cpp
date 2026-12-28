// gompeifield: a command-line client for a GompeiField hub's control API.
//
// On the hub machine it needs no flags: it reads the installed hub's config
// file for the port and trusts the hub's own certificate from its data dir.
// For another machine, give --hub and the hub's --fingerprint (from
// `gompeifieldd tls-fingerprint` on the hub).

#include <algorithm>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <jsoncons/json.hpp>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <termios.h>
#include <unistd.h>
#endif

// httplib after windows.h, as it expects.
#include <httplib.h>
#ifdef CPPHTTPLIB_OPENSSL_SUPPORT
#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#endif

#include "../system_paths.hpp"
#include "gompeifield/hub/bundle.hpp"
#include "gompeifield/hub/hub_config.hpp"
#include "gompeifield/version.hpp"

namespace {

using jsoncons::json;

constexpr int kExitOk = 0;
constexpr int kExitFailed = 1;
constexpr int kExitUsage = 2;

void printUsage(std::FILE* out) {
  std::fputs(
      "usage: gompeifield [options] <command>\n"
      "\n"
      "commands:\n"
      "  status                         the hub's version, ports and tools\n"
      "  tool list                      installed tools and their state\n"
      "  tool start|stop|restart|enable|disable <id>\n"
      "  tool install <file.gftool>     install or upgrade a tool; waits until it's\n"
      "                                 running (or the hub has rolled it back)\n"
      "  tool rollback <id>             go back to the tool's previous version\n"
      "  tool remove <id>               remove an installed bundle\n"
      "  tool pack <dir> [-o <file>]    make a .gftool from a tool folder (no hub)\n"
      "  field get                      print the shared field config (JSON)\n"
      "  field set <file|->             replace it (its version is set for you)\n"
      "  version, --version             this program's version\n"
      "\n"
      "options:\n"
      "  --hub <url>            hub address (default: the installed hub, else\n"
      "                         https://localhost:5800)\n"
      "  --fingerprint <fp>     trust the hub whose certificate has this SHA-256\n"
      "  --cacert <file>        trust the hub's certificate from this PEM file\n"
      "                         (default on the hub machine: its own certificate)\n"
      "  --config <file>        the hub config file to read defaults from\n"
      "  --json                 print the API's JSON instead of a table\n"
      "  --password-stdin       read the field password from stdin\n"
      "  -o, --output <file>    where `tool pack` writes (default: <id>-<version>.gftool)\n"
      "\n"
      "Changes need the field password: from GOMPEIFIELD_PASSWORD, --password-stdin,\n"
      "or a prompt.\n",
      out);
}

struct Options {
  std::string hub;
  std::string fingerprint;
  std::string cacert;
  std::string config;
  bool json = false;
  bool passwordStdin = false;
  std::string output;
  std::vector<std::string> command;
};

std::string upperHex(std::string_view text) {
  std::string out;
  for (const char c : text) {
    if (c != ':' && c != ' ') {
      out += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
  }
  return out;
}

// Where to connect and how to trust it, from the flags and the installed
// hub's config.
struct Target {
  std::string url;     // scheme://host:port
  std::string cacert;  // PEM file to trust, or empty
  std::string fingerprint;
};

std::optional<Target> resolveTarget(const Options& options) {
  Target target;
  target.fingerprint = upperHex(options.fingerprint);
  target.cacert = options.cacert;

  std::filesystem::path config = options.config;
  if (config.empty() && options.hub.empty()) {
    config = gompeifield::installedConfig();
  }
  gompeifield::hub::HubOptions hub;
  bool haveConfig = false;
  if (!config.empty()) {
    if (const auto error = gompeifield::hub::loadHubConfig(config, hub)) {
      std::fprintf(stderr, "gompeifield: %s\n", error->c_str());
      return std::nullopt;
    }
    haveConfig = true;
  }

  if (!options.hub.empty()) {
    target.url = options.hub;
    if (target.url.find("://") == std::string::npos) {
      target.url = "https://" + target.url;
    }
    // LCOV_EXCL_BR_LINE: it starts with a scheme
    while (!target.url.empty() && target.url.back() == '/') {
      target.url.pop_back();
    }
    const auto rest = target.url.substr(target.url.find("://") + 3);
    const auto colon = rest.rfind(':');
    const auto bracket = rest.rfind(']');  // [IPv6]
    if (colon == std::string::npos || (bracket != std::string::npos && colon < bracket)) {
      target.url += ":5800";
    }
  } else {
    std::string host = "localhost";
    if (haveConfig && hub.bindAddress != "0.0.0.0" && !hub.bindAddress.empty()) {
      host = hub.bindAddress;
    }
    const int port = haveConfig ? hub.httpPort : 5800;
    target.url = std::string(haveConfig && !hub.tls ? "http" : "https") + "://" + host + ":" +
                 std::to_string(port);
  }

  if (target.cacert.empty() && target.fingerprint.empty() && haveConfig) {
    const auto cert = hub.tlsCert.empty() ? hub.dataDir / "tls" / "cert.pem" : hub.tlsCert;
    std::error_code ec;
    if (std::filesystem::is_regular_file(cert, ec)) {
      target.cacert = cert.string();
    }
  }
  return target;
}

class Api {
 public:
  explicit Api(Target target) : target_(std::move(target)), client_(target_.url) {
    client_.set_connection_timeout(5, 0);
    client_.set_read_timeout(30, 0);
#ifdef CPPHTTPLIB_OPENSSL_SUPPORT
    if (target_.url.rfind("https://", 0) == 0) {
      if (!target_.fingerprint.empty()) {
        client_.set_session_verifier([this](httplib::tls::session_t session) {
          return checkFingerprint(static_cast<SSL*>(session));
        });
      } else if (!target_.cacert.empty()) {
        client_.set_ca_cert_path(target_.cacert);
        client_.enable_server_certificate_verification(true);
      } else {
        untrusted_ = true;
      }
    }
#endif
  }

  // The response body as JSON; prints the problem and returns nullopt on an
  // error.
  std::optional<json> request(const std::string& method, const std::string& path,
                              const std::optional<json>& body = std::nullopt) {
    return send(method, path, body ? body->to_string() : std::string(), "application/json");
  }

  // Sends `bytes` as the body, for uploads.
  std::optional<json> send(const std::string& method, const std::string& path,
                           const std::string& text, const std::string& contentType) {
    if (untrusted_) {
      std::fputs(
          "gompeifield: can't check this hub's certificate. Give --fingerprint (run\n"
          "`gompeifieldd tls-fingerprint` on the hub) or --cacert.\n",
          stderr);
      return std::nullopt;
    }
    httplib::Headers headers;
    if (!cookie_.empty()) {
      headers.emplace("Cookie", cookie_);
    }
    httplib::Result result;
    if (method == "GET") {
      result = client_.Get(path, headers);
    } else if (method == "POST") {
      result = client_.Post(path, headers, text, contentType);
    } else if (method == "PUT") {
      result = client_.Put(path, headers, text, contentType);
    } else {
      result = client_.Delete(path, headers);
    }
    if (!result) {
      const auto error = result.error();
      // LCOV_EXCL_BR_LINE: both, with this httplib
      if (error == httplib::Error::SSLServerVerification || fingerprintRejected_) {
        std::fprintf(stderr, "gompeifield: %s's certificate isn't the one trusted (%s)\n",
                     target_.url.c_str(),
                     fingerprintRejected_ ? ("fingerprint " + seenFingerprint_).c_str()
                                          : httplib::to_string(error).c_str());
      } else {
        std::fprintf(stderr, "gompeifield: can't reach the hub at %s (%s)\n", target_.url.c_str(),
                     httplib::to_string(error).c_str());
      }
      return std::nullopt;
    }
    if (const auto setCookie = result->get_header_value("Set-Cookie"); !setCookie.empty()) {
      cookie_ = setCookie.substr(0, setCookie.find(';'));
    }
    if (result->status >= 400) {
      lastStatus_ = result->status;
      std::string detail = result->body;
      try {
        const auto problem = json::parse(result->body);
        detail = problem.get_value_or<std::string>(
            "detail", problem.get_value_or<std::string>("title", std::string()));
        for (const char* key : {"issues", "errors"}) {
          if (problem.contains(key) && problem[key].is_array()) {
            for (const auto& issue : problem[key].array_range()) {
              detail += "\n  " + issue.get_value_or<std::string>("path", std::string()) + ": " +
                        issue.get_value_or<std::string>("message", std::string());
            }
          }
        }
      } catch (const std::exception&) {
      }
      std::fprintf(stderr, "gompeifield: %s %s: %d %s\n", method.c_str(), path.c_str(),
                   result->status, detail.c_str());
      return std::nullopt;
    }
    lastStatus_ = result->status;
    if (result->body.empty()) {
      return json::null();
    }
    try {
      return json::parse(result->body);
    } catch (const std::exception& e) {
      std::fprintf(stderr, "gompeifield: the hub sent bad JSON for %s: %s\n", path.c_str(),
                   e.what());
      return std::nullopt;
    }
  }

  bool login(bool fromStdin) {
    std::string password;
    // NOLINTNEXTLINE(concurrency-mt-unsafe): single-threaded
    if (const char* env = std::getenv("GOMPEIFIELD_PASSWORD"); env != nullptr && !fromStdin) {
      password = env;
    } else if (fromStdin) {
      std::getline(std::cin, password);
    } else {
      password = promptPassword();
    }
    if (!password.empty() && password.back() == '\r') {
      password.pop_back();
    }
    json body(jsoncons::json_object_arg);
    body["password"] = password;
    return request("POST", "/api/v1/session", body).has_value();
  }

  void logout() {
    if (!cookie_.empty()) {
      request("DELETE", "/api/v1/session");
    }
  }

  [[nodiscard]] int lastStatus() const { return lastStatus_; }

  // A GET that answers 200 (true) or 404 (false), quietly.
  bool exists(const std::string& path) {
    httplib::Headers headers;
    if (!cookie_.empty()) {
      headers.emplace("Cookie", cookie_);
    }
    const auto result = client_.Get(path, headers);
    // LCOV_EXCL_BR_LINE: needs the hub to go away between two looks
    return !result || result->status != 404;
  }

 private:
#ifdef CPPHTTPLIB_OPENSSL_SUPPORT
  httplib::SSLVerifierResponse checkFingerprint(SSL* ssl) {
    X509* cert = SSL_get1_peer_certificate(ssl);
    if (cert == nullptr) {
      // LCOV_EXCL_LINE: TLS servers always send one
      return httplib::SSLVerifierResponse::CertificateRejected;
    }
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int length = 0;
    const bool ok = X509_digest(cert, EVP_sha256(), digest, &length) == 1;
    X509_free(cert);
    if (!ok) {
      // LCOV_EXCL_LINE: only fails if OpenSSL is broken
      return httplib::SSLVerifierResponse::CertificateRejected;
    }
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string hex;
    seenFingerprint_.clear();
    for (unsigned int i = 0; i < length; ++i) {
      const std::string byte{kHex[digest[i] >> 4], kHex[digest[i] & 0xF]};
      hex += byte;
      seenFingerprint_ += (i == 0 ? "" : ":") + byte;
    }
    if (hex == target_.fingerprint) {
      return httplib::SSLVerifierResponse::CertificateAccepted;
    }
    fingerprintRejected_ = true;
    return httplib::SSLVerifierResponse::CertificateRejected;
  }
#endif

  static std::string promptPassword() {
    std::fputs("field password: ", stderr);
    std::fflush(stderr);
    std::string password;
#ifdef _WIN32
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    const bool console = GetConsoleMode(in, &mode) != 0;
    if (console) {
      SetConsoleMode(in, mode & ~static_cast<DWORD>(ENABLE_ECHO_INPUT));
    }
    std::getline(std::cin, password);
    if (console) {
      SetConsoleMode(in, mode);
    }
#else
    termios old{};
    const bool tty = ::tcgetattr(STDIN_FILENO, &old) == 0;
    if (tty) {
      termios quiet = old;
      quiet.c_lflag &= ~static_cast<tcflag_t>(ECHO);
      ::tcsetattr(STDIN_FILENO, TCSANOW, &quiet);
    }
    std::getline(std::cin, password);
    if (tty) {
      ::tcsetattr(STDIN_FILENO, TCSANOW, &old);
    }
#endif
    std::fputs("\n", stderr);
    return password;
  }

  Target target_;
  httplib::Client client_;
  std::string cookie_;
  bool untrusted_ = false;
  bool fingerprintRejected_ = false;
  std::string seenFingerprint_;
  int lastStatus_ = 0;
};

void printJson(const json& value) { std::cout << jsoncons::pretty_print(value) << "\n"; }

std::string text(const json& object, const char* key) {
  if (!object.is_object() || !object.contains(key) || object[key].is_null()) {
    return "-";
  }
  return object[key].is_string() ? object[key].as<std::string>() : object[key].to_string();
}

void printTools(const json& tools) {
  std::size_t idWidth = 2;
  std::size_t stateWidth = 5;
  for (const auto& tool : tools.array_range()) {
    idWidth = std::max(idWidth, text(tool, "id").size());
    stateWidth = std::max(stateWidth, text(tool, "state").size());
  }
  std::printf("%-*s  %-*s  %-9s  %s\n", static_cast<int>(idWidth), "ID",
              static_cast<int>(stateWidth), "STATE", "VERSION", "NAME");
  for (const auto& tool : tools.array_range()) {
    std::string name = text(tool, "name");
    if (tool.contains("reason")) {
      name += " (" + text(tool, "reason") + ")";
    }
    std::printf("%-*s  %-*s  %-9s  %s\n", static_cast<int>(idWidth), text(tool, "id").c_str(),
                static_cast<int>(stateWidth), text(tool, "state").c_str(),
                text(tool, "version").c_str(), name.c_str());
  }
}

int status(Api& api, const Options& options) {
  const auto hub = api.request("GET", "/api/v1/hub");
  if (!hub) {
    return kExitFailed;
  }
  const auto tools = api.request("GET", "/api/v1/tools");
  const auto session = api.request("GET", "/api/v1/session");
  if (!tools || !session) {
    return kExitFailed;
  }
  if (options.json) {
    json out(jsoncons::json_object_arg);
    out["hub"] = *hub;
    out["tools"] = *tools;
    out["password_set"] = (*session)["password_set"];
    printJson(out);
    return kExitOk;
  }
  std::printf("hub          gompeifieldd %s\n", text(*hub, "version").c_str());
  std::printf("NT4 port     %s\n", text(*hub, "nt4_port").c_str());
  const auto& tls = (*hub)["tls"];
  std::printf("TLS          %s\n", tls.get_value_or<bool>("enabled", false)
                                       ? ("on, " + text(tls, "fingerprint_sha256")).c_str()
                                       : "off");
  std::printf("password     %s\n", (*session).get_value_or<bool>("password_set", false)
                                       ? "set"
                                       : "not set (run `gompeifieldd set-password` on the hub)");
  std::printf("field        version %s\n", text(*hub, "field_version").c_str());
  std::printf("\n");
  printTools(*tools);
  return kExitOk;
}

// Polls the tool until `done` says yes (true: it worked, false: it didn't) or
// `seconds` pass. Prints its state either way.
int waitForTool(Api& api, const Options& options, const std::string& id, int seconds,
                const std::function<std::optional<bool>(const json&)>& done) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
  std::optional<json> detail;
  std::optional<bool> outcome;
  while (true) {
    detail = api.request("GET", "/api/v1/tools/" + id);
    if (!detail) {
      return kExitFailed;
    }
    outcome = done(*detail);
    // LCOV_EXCL_BR_LINE: needs a tool that is stuck for a minute
    if (outcome || std::chrono::steady_clock::now() >= deadline) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
  }
  if (options.json) {
    printJson(*detail);
  } else {
    std::printf("%s: %s %s (%s)\n", id.c_str(), text(*detail, "version").c_str(),
                text(*detail, "state").c_str(), text(*detail, "source").c_str());
  }
  if (!outcome) {
    // LCOV_EXCL_START: needs a tool that is stuck for a minute
    std::fprintf(stderr, "gompeifield: %s didn't settle within %d s\n", id.c_str(), seconds);
    return kExitFailed;
    // LCOV_EXCL_STOP
  }
  return *outcome ? kExitOk : kExitFailed;
}

// False while the tool is on its way to another state.
bool settled(const json& detail) {
  const auto state = text(detail, "state");
  return !detail.get_value_or<bool>("upgrading", false) &&
         !detail.get_value_or<bool>("on_probation", false) && state != "starting" &&
         state != "registering" && state != "stopping";
}

int installBundle(Api& api, const Options& options, const std::string& file) {
  std::string error;
  const auto bytes = gompeifield::hub::bundle::readArchive(file, &error);
  if (!bytes) {
    std::fprintf(stderr, "gompeifield: %s\n", error.c_str());
    return kExitFailed;
  }
  if (!api.login(options.passwordStdin)) {
    return kExitFailed;
  }
  const auto hub = api.request("GET", "/api/v1/hub");
  if (!hub) {
    return kExitFailed;
  }
  const auto limit = hub->get_value_or<std::uint64_t>("max_bundle_bytes", 0);
  if (limit != 0 && bytes->size() > limit) {
    std::fprintf(stderr, "gompeifield: %s is %zu bytes; this hub takes bundles up to %llu\n",
                 file.c_str(), bytes->size(), static_cast<unsigned long long>(limit));
    return kExitFailed;
  }
  const auto result = api.send("POST", "/api/v1/tools", *bytes, "application/octet-stream");
  if (!result) {
    api.logout();
    return kExitFailed;
  }
  const auto id = text((*result)["tool"], "id");
  const auto version = text(*result, "version");
  const auto replaces = (*result)["replaces"];
  std::fprintf(stderr, "gompeifield: installing %s %s%s\n", id.c_str(), version.c_str(),
               replaces.is_string() ? (" over " + replaces.as<std::string>()).c_str() : "");
  // Wait out the stop of the old version, the start of the new one and its
  // probation (the hub's default is 30 s), or a rollback.
  std::optional<json> before;
  const int code = waitForTool(api, options, id, 120, [&](const json& d) -> std::optional<bool> {
    if (!before) {
      before = d["last_rollback"];
    }
    if (d["last_rollback"] != *before && d["last_rollback"].is_object() &&
        text(d["last_rollback"], "from") == version) {
      std::fprintf(stderr, "gompeifield: the hub rolled %s back to %s: %s\n", id.c_str(),
                   text(d["last_rollback"], "to").c_str(),
                   text(d["last_rollback"], "reason").c_str());
      return false;
    }
    if (!settled(d) || text(d, "version") != version) {
      return std::nullopt;
    }
    const auto state = text(d, "state");
    if (state == "running" || state == "stopped") {
      return true;
    }
    std::fprintf(stderr, "gompeifield: %s %s is %s\n", id.c_str(), version.c_str(), state.c_str());
    return false;
  });
  api.logout();
  return code;
}

int changeBundle(Api& api, const Options& options, const std::string& verb, const std::string& id) {
  if (!api.login(options.passwordStdin)) {
    return kExitFailed;
  }
  const auto result = verb == "rollback" ? api.request("POST", "/api/v1/tools/" + id + "/rollback")
                                         : api.request("DELETE", "/api/v1/tools/" + id);
  if (!result) {
    api.logout();
    return kExitFailed;
  }
  int code = kExitOk;
  if (verb == "remove" && api.lastStatus() == 204) {
    // Gone once it has stopped.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    bool gone = false;
    // LCOV_EXCL_BR_LINE: needs a tool that is stuck for a minute
    while (!gone && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(250));
      gone = !api.exists("/api/v1/tools/" + id);
    }
    // LCOV_EXCL_BR_LINE: needs a tool that is stuck for a minute
    if (gone) {
      std::printf("%s: removed\n", id.c_str());
    } else {
      // LCOV_EXCL_START: needs a tool that is stuck for a minute
      std::fprintf(stderr, "gompeifield: %s is still there after 60 s\n", id.c_str());
      code = kExitFailed;
      // LCOV_EXCL_STOP
    }
  } else {
    code = waitForTool(api, options, id, 60, [](const json& d) -> std::optional<bool> {
      if (!settled(d)) {
        return std::nullopt;
      }
      const auto state = text(d, "state");
      return state == "running" || state == "stopped" || state == "disabled";
    });
  }
  api.logout();
  return code;
}

// Checks a tool folder as the hub would, then zips it.
int packBundle(const Options& options, const std::string& dir) {
  const gompeifield::manifest::ManifestLoader loader;
  const auto checked = gompeifield::hub::bundle::checkToolDir(dir, loader, std::nullopt);
  for (const auto& issue : checked.issues) {
    std::fprintf(stderr, "gompeifield: %s: %s\n", issue.path.c_str(), issue.message.c_str());
  }
  if (!checked.tool) {
    return kExitFailed;
  }
  const auto out =
      options.output.empty()
          ? std::filesystem::path(gompeifield::hub::bundle::fileName(checked.tool->manifest))
          : std::filesystem::path(options.output);
  if (const auto error = gompeifield::hub::bundle::pack(dir, out)) {
    std::fprintf(stderr, "gompeifield: %s\n", error->c_str());
    return kExitFailed;
  }
  std::printf("%s\n", out.string().c_str());
  return kExitOk;
}

int toolCommand(Api& api, const Options& options) {
  const auto& cmd = options.command;
  if (cmd.size() < 2) {
    printUsage(stderr);
    return kExitUsage;
  }
  const auto& verb = cmd[1];
  if (verb == "list" && cmd.size() == 2) {
    const auto tools = api.request("GET", "/api/v1/tools");
    if (!tools) {
      return kExitFailed;
    }
    options.json ? printJson(*tools) : printTools(*tools);
    return kExitOk;
  }
  if (verb == "install" && cmd.size() == 3) {
    return installBundle(api, options, cmd[2]);
  }
  if ((verb == "rollback" || verb == "remove") && cmd.size() == 3) {
    return changeBundle(api, options, verb, cmd[2]);
  }
  if ((verb == "start" || verb == "stop" || verb == "restart" || verb == "enable" ||
       verb == "disable") &&
      cmd.size() == 3) {
    if (!api.login(options.passwordStdin)) {
      return kExitFailed;
    }
    // A restart is done when a new process is running.
    std::string oldPid;
    if (verb == "restart") {
      const auto before = api.request("GET", "/api/v1/tools/" + cmd[2]);
      if (!before) {
        return kExitFailed;
      }
      oldPid = text(*before, "pid");
    }
    auto result = api.request("POST", "/api/v1/tools/" + cmd[2] + "/" + verb);
    api.logout();
    if (!result) {
      return kExitFailed;
    }
    // Wait (up to 30 s) for the state the command asks for. Enabling a tool
    // doesn't start it: it only has to stop being disabled.
    const std::string want = verb == "disable"  ? "disabled"
                             : verb == "stop"   ? "stopped"
                             : verb == "enable" ? "not disabled"
                                                : "running";
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    // Restart and enable answer with the state from before; poll at least once.
    std::string state = verb == "restart"  ? "-"
                        : verb == "enable" ? "disabled"
                                           : text(*result, "state");
    const auto done = [&] {
      if (verb == "enable") {
        return state != "disabled";
      }
      return state == want && (verb != "restart" || text(*result, "pid") != oldPid);
    };
    // LCOV_EXCL_BR_LINE: needs a tool that is stuck for 30 s
    while (!done() && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(250));
      result = api.request("GET", "/api/v1/tools/" + cmd[2]);
      if (!result) {
        return kExitFailed;
      }
      state = text(*result, "state");
    }
    if (options.json) {
      printJson(*result);
    } else {
      std::printf("%s: %s\n", cmd[2].c_str(), state.c_str());
    }
    if (!done()) {
      // LCOV_EXCL_START: needs a tool that is stuck for 30 s
      std::fprintf(stderr, "gompeifield: %s is %s, not %s, after 30 s\n", cmd[2].c_str(),
                   state.c_str(), want.c_str());
      return kExitFailed;
      // LCOV_EXCL_STOP
    }
    return kExitOk;
  }
  printUsage(stderr);
  return kExitUsage;
}

int fieldCommand(Api& api, const Options& options) {
  const auto& cmd = options.command;
  if (cmd.size() == 2 && cmd[1] == "get") {
    const auto field = api.request("GET", "/api/v1/field");
    if (!field) {
      return kExitFailed;
    }
    printJson(*field);
    return kExitOk;
  }
  if (cmd.size() == 3 && cmd[1] == "set") {
    std::string body;
    if (cmd[2] == "-") {
      std::ostringstream in;
      in << std::cin.rdbuf();
      body = in.str();
    } else {
      std::ifstream file(cmd[2], std::ios::binary);
      if (!file) {
        std::fprintf(stderr, "gompeifield: can't read %s\n", cmd[2].c_str());
        return kExitFailed;
      }
      std::ostringstream in;
      in << file.rdbuf();
      body = in.str();
    }
    json field;
    try {
      field = json::parse(body);
    } catch (const std::exception& e) {
      std::fprintf(stderr, "gompeifield: %s isn't JSON: %s\n", cmd[2].c_str(), e.what());
      return kExitFailed;
    }
    if (!field.is_object()) {
      std::fputs("gompeifield: the field config must be a JSON object\n", stderr);
      return kExitFailed;
    }
    const auto current = api.request("GET", "/api/v1/field");
    if (!current) {
      return kExitFailed;
    }
    field["version"] = current->get_value_or<long long>("version", 0) + 1;
    if (!api.login(options.passwordStdin)) {
      return kExitFailed;
    }
    const auto saved = api.request("PUT", "/api/v1/field", field);
    api.logout();
    if (!saved) {
      return kExitFailed;
    }
    std::printf("field config saved (version %s)\n", text(*saved, "version").c_str());
    return kExitOk;
  }
  printUsage(stderr);
  return kExitUsage;
}

}  // namespace

int main(int argc, char** argv) {
#ifndef _WIN32
  // The hub may refuse an upload (413) before taking all of it.
  std::signal(SIGPIPE, SIG_IGN);
#endif
  Options options;
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg = argv[i];
    const auto value = [&](std::string& out) {
      if (i + 1 >= argc) {
        std::fprintf(stderr, "gompeifield: %s needs a value\n", argv[i]);
        return false;
      }
      out = argv[++i];
      return true;
    };
    bool ok = true;
    if (arg == "-h" || arg == "--help") {
      printUsage(stdout);
      return kExitOk;
    }
    if (arg == "--hub") {
      ok = value(options.hub);
    } else if (arg == "--fingerprint") {
      ok = value(options.fingerprint);
    } else if (arg == "--cacert") {
      ok = value(options.cacert);
    } else if (arg == "--config") {
      ok = value(options.config);
    } else if (arg == "--version") {
      options.command.emplace_back(arg);
    } else if (arg == "--json") {
      options.json = true;
    } else if (arg == "--password-stdin") {
      options.passwordStdin = true;
    } else if (arg == "-o" || arg == "--output") {
      ok = value(options.output);
      // LCOV_EXCL_BR_LINE: one longer than a character is never "-"
    } else if (arg.size() > 1 && arg[0] == '-' && arg != "-") {
      std::fprintf(stderr, "gompeifield: unknown option '%s'\n", argv[i]);
      ok = false;
    } else {
      options.command.emplace_back(arg);
    }
    if (!ok) {
      printUsage(stderr);
      return kExitUsage;
    }
  }
  if (options.command.empty()) {
    printUsage(stderr);
    return kExitUsage;
  }
  const auto& name = options.command[0];
  if (name == "version" || name == "--version") {
    std::printf("gompeifield %s\n", gompeifield::kVersion);
    return kExitOk;
  }

  // Packing needs no hub.
  if (name == "tool" && options.command.size() == 3 && options.command[1] == "pack") {
    try {
      return packBundle(options, options.command[2]);
      // LCOV_EXCL_START: a safety net, packing reports its errors
    } catch (const std::exception& e) {
      std::fprintf(stderr, "gompeifield: %s\n", e.what());
      return kExitFailed;
    }
    // LCOV_EXCL_STOP
  }

  try {
    const auto target = resolveTarget(options);
    if (!target) {
      return kExitUsage;
    }
    Api api(*target);
    if (name == "status" && options.command.size() == 1) {
      return status(api, options);
    }
    if (name == "tool") {
      return toolCommand(api, options);
    }
    if (name == "field") {
      return fieldCommand(api, options);
    }
  } catch (const std::exception& e) {
    std::fprintf(stderr, "gompeifield: %s\n", e.what());
    return kExitFailed;
  }
  std::fprintf(stderr, "gompeifield: unknown command '%s'\n", name.c_str());
  printUsage(stderr);
  return kExitUsage;
}
