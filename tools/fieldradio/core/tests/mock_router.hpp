#pragma once

// A stand-in for an OpenWrt router's management API: ubus over HTTPS, with
// staged UCI changes, apply with rollback, and sessions. It has two addresses,
// like the real one before and after setup: 127.0.0.1 until its network has a
// gf_team interface, and 127.0.0.2 from then on.

#include <httplib.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <jsoncons/json.hpp>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

#include "gompeifield/fieldradio/uci.hpp"
#include "gompeifield/tls/certificate.hpp"
#include "gompeifield/util/files.hpp"

namespace gompeifield::fieldradio::testing {

inline constexpr const char* kSetupAddress = "127.0.0.1";
inline constexpr const char* kTeamAddress = "127.0.0.2";

inline UciState stateFromFile(const std::filesystem::path& file) {
  UciState out;
  const auto text = util::readFile(file);
  if (!text) {
    throw std::runtime_error("can't read " + file.string());
  }
  const json all = json::parse(*text);
  for (const auto& package : all.object_range()) {
    out[std::string(package.key())] = packageFromUbus(package.value());
  }
  return out;
}

class MockRouter {
 public:
  explicit MockRouter(const std::filesystem::path& dir)
      : certificate_(tls::loadOrCreate(dir / "router-tls", "OpenWrt", {{"OpenWrt"}, {}})),
        server_(certificate_.certificate.string().c_str(),
                certificate_.privateKey.string().c_str()) {
    server_.Post("/ubus", [this](const httplib::Request& request, httplib::Response& response) {
      const std::lock_guard<std::mutex> lock(mutex_);
      rollBackIfDue();
      if (request.local_addr != address()) {
        response.status = 503;
        response.set_content("not here", "text/plain");
        return;
      }
      const json call = json::parse(request.body);
      const json& params = call.at("params");
      json reply(jsoncons::json_object_arg);
      const std::string method =
          params.at(1).as<std::string>() + " " + params.at(2).as<std::string>();
      ++calls_[method];
      if (const auto canned = canned_.find(method); canned != canned_.end()) {
        response.set_content(canned->second, "application/json");
        return;
      }
      answer(method, params.at(0).as<std::string>(), params.at(3), reply);
      response.set_content(reply.to_string(), "application/json");
    });
    server_.set_tcp_nodelay(true);
    port_ = server_.bind_to_any_port("0.0.0.0");
    thread_ = std::thread([this] { server_.listen_after_bind(); });
    server_.wait_until_ready();
  }
  ~MockRouter() { stop(); }
  MockRouter(const MockRouter&) = delete;
  MockRouter& operator=(const MockRouter&) = delete;

  void stop() {
    server_.stop();
    if (thread_.joinable()) {
      thread_.join();
    }
  }

  [[nodiscard]] int port() const { return port_; }
  [[nodiscard]] const std::string& fingerprint() const { return certificate_.fingerprint; }

  // Reads or changes the router, between calls.
  template <typename Work>
  auto with(Work work) {
    const std::lock_guard<std::mutex> lock(mutex_);
    return work(*this);
  }
  UciState state() {
    const std::lock_guard<std::mutex> lock(mutex_);
    rollBackIfDue();
    return state_;
  }
  void setState(UciState state) {
    const std::lock_guard<std::mutex> lock(mutex_);
    state_ = std::move(state);
  }
  int calls(const std::string& method) {
    const std::lock_guard<std::mutex> lock(mutex_);
    return calls_[method];
  }
  // Answers every such call with this text; empty: normally again.
  void answerWith(const std::string& method, const std::string& body) {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (body.empty()) {
      canned_.erase(method);
    } else {
      canned_[method] = body;
    }
  }
  bool confirmed() {
    const std::lock_guard<std::mutex> lock(mutex_);
    return !rollback_;
  }

  // Use inside with().
  std::string password = "router-password";
  std::map<std::string, bool> reachable;  // ping
  int leases = 0;
  bool uplinkUp = true;
  bool uplinkHasAddress = true;
  std::int64_t received = 1000;
  std::int64_t sent = 500;
  bool vanishAfterApply = false;  // the new settings cut the router off

 private:
  using Clock = std::chrono::steady_clock;

  std::string address() const {
    if (rollback_ && vanishAfterApply) {
      return "nowhere";
    }
    const auto network = state_.find("network");
    return network != state_.end() && network->second.contains("gf_team") ? kTeamAddress
                                                                          : kSetupAddress;
  }

  void rollBackIfDue() {
    if (rollback_ && Clock::now() >= rollback_->first) {
      state_ = rollback_->second;
      rollback_.reset();
    }
  }

  static json ok(json data) {
    json result(jsoncons::json_array_arg);
    result.push_back(0);
    result.push_back(std::move(data));
    return result;
  }
  static json code(int value) {
    json result(jsoncons::json_array_arg);
    result.push_back(value);
    return result;
  }

  static Options optionsOf(const json& values) {
    json section(jsoncons::json_object_arg);
    section["s"] = values;
    return packageFromUbus(section)["s"].options;
  }

  void answer(const std::string& method, const std::string& session, const json& args,
              json& reply) {
    if (method == "session login") {
      if (args.at("password").as<std::string>() != password) {
        reply["result"] = code(6);
        return;
      }
      session_ = "session-" + std::to_string(++sessions_);
      staged_ = state_;
      json data(jsoncons::json_object_arg);
      data["ubus_rpc_session"] = session_;
      reply["result"] = ok(data);
      return;
    }
    if (session != session_) {
      reply["error"] = json::parse(R"({"code": -32002, "message": "Access denied"})");
      return;
    }
    if (method.starts_with("uci ")) {
      reply["result"] = uci(method.substr(4), args);
    } else if (method == "system board") {
      reply["result"] = ok(json::parse(R"({"release": {"description": "OpenWrt mock"}})"));
    } else if (method == "network.interface dump") {
      json all = json::parse(R"({"interface": [{"interface": "loopback", "up": true}]})");
      if (state_["network"].contains("gf_uplink")) {
        json uplink = json::parse(R"({"interface": "gf_uplink", "ipv4-address": []})");
        uplink["up"] = uplinkUp;
        if (uplinkUp) {
          uplink["l3_device"] = "wan";
        }
        if (uplinkUp && uplinkHasAddress) {
          uplink["ipv4-address"].push_back(json::parse(R"({"address": "203.0.113.7"})"));
        }
        all["interface"].push_back(uplink);
      }
      reply["result"] = ok(all);
    } else if (method == "network.device status") {
      json data = json::parse(R"({"statistics": {}})");
      data["statistics"]["rx_bytes"] = received;
      data["statistics"]["tx_bytes"] = sent;
      reply["result"] = ok(data);
    } else if (method == "luci-rpc getDHCPLeases") {
      json data = json::parse(R"({"dhcp_leases": []})");
      for (int i = 0; i < leases; ++i) {
        data["dhcp_leases"].push_back(json(jsoncons::json_object_arg));
      }
      reply["result"] = ok(data);
    } else if (method == "file exec") {
      json data(jsoncons::json_object_arg);
      const auto host = args.at("params").at(args.at("params").size() - 1).as<std::string>();
      data["code"] = reachable[host] ? 0 : 1;
      reply["result"] = ok(data);
    } else {
      reply["error"] = json::parse(R"({"code": -32000, "message": "Object not found"})");
    }
  }

  json uci(const std::string& method, const json& args) {
    if (method == "confirm") {
      if (!rollback_) {
        return code(5);
      }
      rollback_.reset();
      return code(0);
    }
    if (method == "apply") {
      if (rollback_) {
        return code(6);
      }
      rollback_.emplace(Clock::now() + std::chrono::seconds(args.at("timeout").as<int>()) / speedup,
                        state_);
      state_ = staged_;
      return code(0);
    }
    const std::string package = args.at("config").as<std::string>();
    if (method == "revert") {
      staged_[package] = state_[package];
      return code(0);
    }
    if (method == "get") {
      if (!state_.contains(package)) {
        return code(4);
      }
      json data(jsoncons::json_object_arg);
      data["values"] = packageToUbus(state_[package]);
      return ok(data);
    }
    Package& target = staged_[package];
    if (method == "add") {
      Section section{args.at("type").as<std::string>(), optionsOf(args.at("values")),
                      !args.contains("name")};
      const std::string name = section.anonymous ? "cfgnew" + std::to_string(++unnamed_)
                                                 : args.at("name").as<std::string>();
      target[name] = section;
      return code(0);
    }
    const auto section = target.find(args.at("section").as<std::string>());
    if (section == target.end()) {
      return code(4);
    }
    if (method == "set") {
      for (const auto& [name, value] : optionsOf(args.at("values"))) {
        section->second.options[name] = value;
      }
    } else if (args.contains("options")) {
      for (const auto& option : args.at("options").array_range()) {
        section->second.options.erase(option.as<std::string>());
      }
    } else {
      target.erase(section);
    }
    return code(0);
  }

 public:
  int speedup = 1;  // divides the rollback time

 private:
  tls::Material certificate_;
  httplib::SSLServer server_;
  std::thread thread_;
  int port_ = 0;

  std::mutex mutex_;
  std::map<std::string, int> calls_;
  std::map<std::string, std::string> canned_;
  UciState state_;
  UciState staged_;
  std::string session_ = "none";
  int sessions_ = 0;
  int unnamed_ = 0;
  std::optional<std::pair<Clock::time_point, UciState>> rollback_;
};

}  // namespace gompeifield::fieldradio::testing
