#pragma once

// The router's management API: ubus over JSON-RPC and HTTPS (uhttpd-mod-ubus
// and rpcd, both in OpenWrt's stock images), logged in as one of its users.

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "gompeifield/fieldradio/uci.hpp"

namespace gompeifield::fieldradio {

class RouterError : public std::runtime_error {
 public:
  enum class Kind {
    kUnreachable,  // no answer, or not an answer ubus gives
    kUntrusted,    // another certificate than the pinned one, or none pinned yet
    kDenied,       // wrong password, session over, or a call its user may not make
    kFailed,       // the router couldn't do it
  };
  RouterError(Kind kind, const std::string& what) : std::runtime_error(what), kind_(kind) {}
  [[nodiscard]] Kind kind() const { return kind_; }

 private:
  Kind kind_;
};

struct Endpoint {
  std::string address;
  int port = 443;
  std::string certificateSha256;  // "AB:CD:..."; empty trusts nothing
  std::chrono::milliseconds timeout{2000};
};

struct UplinkStatus {
  bool up = false;
  std::string address;
  std::int64_t receivedBytes = 0;
  std::int64_t sentBytes = 0;
};

// One HTTPS connection and login. Every method throws RouterError.
class Router {
 public:
  Router(Endpoint endpoint, const std::string& user, const std::string& password);
  // Takes over a session made at another of the router's addresses.
  Router(Endpoint endpoint, std::string session);
  ~Router();
  Router(const Router&) = delete;
  Router& operator=(const Router&) = delete;

  [[nodiscard]] const std::string& address() const { return endpoint_.address; }
  [[nodiscard]] const std::string& session() const { return session_; }

  // "OpenWrt 25.12.7 ..."
  std::string version();
  UciState readState();

  // Makes `changes` live. Unless confirm() follows within `timeout`, the
  // router goes back to how it was. Changes nothing if it throws.
  void apply(const std::vector<Change>& changes, std::chrono::seconds timeout);
  void confirm();

  UplinkStatus uplink();
  int leaseCount();
  // From the router, so it also works when the hub isn't on that network.
  bool ping(const std::string& host);

 private:
  json call(const std::string& object, const std::string& method, json arguments);
  std::optional<json> tryCall(const std::string& object, const std::string& method, json arguments);
  void stage(const Change& change);

  struct Connection;

  Endpoint endpoint_;
  std::string session_;
  std::unique_ptr<Connection> connection_;
};

}  // namespace gompeifield::fieldradio
