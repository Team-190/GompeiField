// gf-test-tool: a tool that follows the GompeiField tool contract
// (docs/TOOL-SDK.md) and can misbehave on purpose, for the hub's
// integration tests. Hand-written against the wire protocol, not an SDK.
//
//   --mode normal           register, heartbeat, answer actions, exit on shutdown
//   --mode crash            exit 3 shortly after starting
//   --mode hang             register, then stop sending heartbeats
//   --mode ignore-shutdown  like normal, but ignore `shutdown`; also starts a
//                           grandchild and writes its pid to <data>/grandchild.pid
//   --mode no-register      never connect to the hub
//   --mode bad-sha          register with a wrong manifest hash
//   --mode bad-id           register as another tool
//   --mode bad-sdk          register with an SDK version no hub supports
//   --mode wont-stop        like normal, but stay until killed, connected or not
//   --mode drop             register, then close the channel and stay
//   --mode drop-and-return  the same, but connect again and go on like normal
//   --mode heartbeat-first  send a heartbeat before registering
//   --mode odd-messages     like normal, but first send messages the hub can't
//                           use and unhappy heartbeats; register again on shutdown
//   --mode reconnect        like normal, but on a second channel opened after
//                           registering on the first
//   --mode sleep            (internal) sleep until killed
//
// Config: {"exit_config_error": bool} exits 78 when true.
// Actions: echo (returns params as data), fail (ok=false), slow (never answers).
// NT4: publishes /GompeiField/<id>/counter and .../config_version.

#include <httplib.h>
#include <networktables/IntegerTopic.h>
#include <networktables/NetworkTableInstance.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <jsoncons/json.hpp>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "gompeifield/util/crypto.hpp"
#include "gompeifield/util/files.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace {

using jsoncons::json;
using namespace std::chrono_literals;

std::string env(const char* name) {
  const char* value = std::getenv(name);
  return value != nullptr ? value : "";
}

[[noreturn]] void sleepForever() {
  while (true) {
    std::this_thread::sleep_for(1s);
  }
}

long startGrandchild(const char* self) {
#ifdef _WIN32
  std::wstring cmd = L"\"" + std::filesystem::path(self).wstring() + L"\" --mode sleep";
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION info{};
  if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                      nullptr, &startup, &info)) {
    return -1;
  }
  CloseHandle(info.hThread);
  CloseHandle(info.hProcess);
  return static_cast<long>(info.dwProcessId);
#else
  const pid_t pid = ::fork();
  if (pid == 0) {
    ::execl(self, self, "--mode", "sleep", static_cast<char*>(nullptr));
    ::_exit(127);
  }
  return static_cast<long>(pid);
#endif
}

class Channel {
 public:
  Channel(const std::string& url, const std::string& token)
      : ws_(url, {{"Authorization", "Bearer " + token}}) {}
  bool connect() {
    ws_.set_read_timeout(0, 200'000);
#ifdef CPPHTTPLIB_OPENSSL_SUPPORT
    // Trust exactly the hub's certificate (GOMPEIFIELD_HUB_CA), and check it.
    if (const auto ca = env("GOMPEIFIELD_HUB_CA"); !ca.empty()) {
      ws_.set_ca_cert_path(ca);
    }
    ws_.enable_server_certificate_verification(true);
#endif
    return static_cast<bool>(ws_.connect());
  }
  bool send(const json& message) {
    const std::lock_guard<std::mutex> lock(mutex_);
    return ws_.send(message.to_string());
  }
  bool sendRaw(const std::string& text) {
    const std::lock_guard<std::mutex> lock(mutex_);
    return ws_.send(text);
  }
  bool sendBinary(const std::string& bytes) {
    const std::lock_guard<std::mutex> lock(mutex_);
    return ws_.send(bytes.data(), bytes.size());
  }
  httplib::ws::ReadResult read(std::string& text) { return ws_.read(text); }

 private:
  httplib::ws::WebSocketClient ws_;
  std::mutex mutex_;
};

}  // namespace

int main(int argc, char** argv) {
  std::string mode = "normal";
  for (int i = 1; i + 1 < argc; ++i) {
    if (std::string(argv[i]) == "--mode") {
      mode = argv[i + 1];
    }
  }
  if (mode == "sleep") {
    sleepForever();
  }
  std::cout << "test tool starting in mode " << mode << std::endl;
  if (mode == "crash") {
    std::this_thread::sleep_for(200ms);
    std::cerr << "crashing on purpose" << std::endl;
    return 3;
  }
  if (mode == "no-register") {
    sleepForever();
  }
  if (mode == "ignore-shutdown") {
    const long pid = startGrandchild(argv[0]);
    const auto file = std::filesystem::path(env("GOMPEIFIELD_DATA_DIR")) / "grandchild.pid";
    gompeifield::util::writeFileAtomic(file, std::to_string(pid));
  }

  const std::string toolId = env("GOMPEIFIELD_TOOL_ID");
  std::string url = env("GOMPEIFIELD_HUB_URL");
  if (url.rfind("https://", 0) == 0) {
    url = "wss://" + url.substr(8);
  } else if (url.rfind("http://", 0) == 0) {
    url = "ws://" + url.substr(7);
  }
  url += "/api/v1/ws";

  // NT4 client: proves tools can publish under their own prefix.
  auto nt = nt::NetworkTableInstance::Create();
  const std::string ntServer = env("GOMPEIFIELD_NT_SERVER");
  const auto colon = ntServer.rfind(':');
  nt.SetServer(ntServer.substr(0, colon).c_str(),
               static_cast<unsigned int>(std::stoi(ntServer.substr(colon + 1))));
  nt.StartClient4(toolId);
  auto counter = nt.GetIntegerTopic("/GompeiField/" + toolId + "/counter").Publish();
  auto configVersion = nt.GetIntegerTopic("/GompeiField/" + toolId + "/config_version").Publish();

  auto channelOwner = std::make_unique<Channel>(url, env("GOMPEIFIELD_TOKEN"));
  if (!channelOwner->connect()) {
    std::cerr << "can't connect to " << url << std::endl;
    return 1;
  }
  const auto manifest = gompeifield::util::readFile("gompeifield-tool.toml");
  json reg(jsoncons::json_object_arg);
  reg["type"] = "register";
  reg["tool_id"] = mode == "bad-id" ? "someone-else" : toolId;
  reg["manifest_sha256"] =
      mode == "bad-sha"
          ? std::string(64, '0')
          : gompeifield::util::toHex(gompeifield::util::sha256(manifest.value_or("")));
#ifdef _WIN32
  reg["pid"] = static_cast<long>(GetCurrentProcessId());
#else
  reg["pid"] = static_cast<long>(::getpid());
#endif
  reg["sdk_version"] = mode == "bad-sdk" ? "99" : "1";
  reg["streams"] = json(jsoncons::json_array_arg);
  if (mode == "odd-messages") {
    reg["streams"].push_back("camera");
    reg["streams"].push_back(5);
  }
  const auto heartbeat = [](const char* status) {
    json beat(jsoncons::json_object_arg);
    beat["type"] = "heartbeat";
    beat["status"] = status;
    static std::atomic<int> count{0};
    beat["reason"] = "beat " + std::to_string(++count);
    return beat;
  };
  if (mode == "heartbeat-first") {
    channelOwner->send(heartbeat("ok"));
  }
  channelOwner->send(reg);
  if (mode == "reconnect") {
    auto second = std::make_unique<Channel>(url, env("GOMPEIFIELD_TOKEN"));
    if (!second->connect()) {
      return 1;
    }
    std::string text;
    while (channelOwner->read(text) == httplib::ws::ReadResult::Timeout) {
    }
    reg["streams"] = "none";
    second->send(reg);
    second->send(reg);  // once more: no harm done
    for (auto r = channelOwner->read(text); r != httplib::ws::ReadResult::Fail;) {
      r = channelOwner->read(text);
    }
    std::cout << "the first channel was closed" << std::endl;
    channelOwner = std::move(second);
  }
  if (mode == "drop" || mode == "drop-and-return") {
    std::string text;
    while (channelOwner->read(text) == httplib::ws::ReadResult::Timeout) {
    }
    channelOwner.reset();
    if (mode == "drop") {
      sleepForever();
    }
    std::this_thread::sleep_for(100ms);
    channelOwner = std::make_unique<Channel>(url, env("GOMPEIFIELD_TOKEN"));
    if (!channelOwner->connect()) {
      return 1;
    }
    channelOwner->send(reg);
  }
  Channel& channel = *channelOwner;
  if (mode == "odd-messages") {
    channel.sendBinary("\x01\x02");
    channel.sendRaw("not json");
    channel.sendRaw("[]");
    channel.sendRaw(R"({"type": "log", "message": 5})");
    channel.sendRaw(R"({"type": "log", "message": "at level five", "level": 5})");
    channel.send(heartbeat("degraded"));
    channel.send(heartbeat("error"));
    std::cout << "sent every odd message" << std::endl;
  }

  std::atomic<bool> done{false};
  std::atomic<long long> heartbeatMs{0};
  std::thread heartbeats([&] {
    std::int64_t n = 0;
    while (!done) {
      const auto interval = heartbeatMs.load();
      if (interval > 0 && mode != "hang") {
        channel.send(heartbeat(mode == "unwell" ? "degraded" : "ok"));
        counter.Set(++n);
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(interval > 0 ? interval : 50));
    }
  });

  int exitCode = 0;
  std::string text;
  while (!done) {
    const auto result = channel.read(text);
    if (result == httplib::ws::ReadResult::Timeout) {
      continue;
    }
    if (result != httplib::ws::ReadResult::Text) {
      std::cerr << "control channel closed" << std::endl;
      if (mode == "wont-stop") {
        sleepForever();
      }
      exitCode = 1;
      break;
    }
    const auto message = json::parse(text);
    const auto type = message["type"].as<std::string>();
    if (type == "registered") {
      heartbeatMs = message["heartbeat_interval_ms"].as<long long>();
      std::cout << "registered, heartbeat every " << heartbeatMs << " ms" << std::endl;
    } else if (type == "configure") {
      const auto version = message["config"]["version"].as<std::int64_t>();
      const auto& config = message["config"]["config"];
      std::cout << "configured version " << version << ", field version "
                << message["field"]["version"].as<std::int64_t>() << std::endl;
      configVersion.Set(version);
      if (config.get_value_or<bool>("exit_config_error", false)) {
        std::cerr << "config says exit_config_error" << std::endl;
        exitCode = 78;
        break;
      }
      json log(jsoncons::json_object_arg);
      log["type"] = "log";
      log["level"] = "info";
      log["message"] = "sdk log: applied config " + std::to_string(version);
      channel.send(log);
    } else if (type == "action.call") {
      const auto action = message["action"].as<std::string>();
      if (action == "slow") {
        std::cout << "slow action called" << std::endl;
        continue;
      }
      json reply(jsoncons::json_object_arg);
      reply["type"] = "action.result";
      reply["call_id"] = message["call_id"];
      json outcome(jsoncons::json_object_arg);
      outcome["ok"] = action != "fail";
      if (mode == "unwell" && action == "fail") {
        outcome["ok"] = "no";  // not a boolean
      }
      if (action == "echo") {
        outcome["data"] =
            message.contains("params") ? message["params"] : json(jsoncons::json_object_arg);
      } else {
        outcome["message"] = "failed on purpose";
      }
      reply["result"] = std::move(outcome);
      channel.send(reply);
    } else if (type == "shutdown") {
      std::cout << "shutdown requested" << std::endl;
      if (mode == "wont-stop") {
        sleepForever();
      }
      if (mode == "odd-messages") {
        channel.send(reg);
      }
      if (mode == "ignore-shutdown" || mode == "odd-messages") {
        continue;
      }
      break;
    }
  }
  done = true;
  heartbeats.join();
  counter = {};
  configVersion = {};
  nt::NetworkTableInstance::Destroy(nt);
  std::cout << "exiting with " << exitCode << std::endl;
  return exitCode;
}
