#include "gompeifield/fieldradio/router.hpp"

#include <httplib.h>

#include <algorithm>
#include <cctype>
#include <set>
#include <string_view>
#include <utility>

#include "gompeifield/fieldradio/render.hpp"
#include "gompeifield/util/crypto.hpp"

namespace gompeifield::fieldradio {
namespace {

constexpr const char* kNoSession = "00000000000000000000000000000000";
// ubus status codes (libubus, enum ubus_msg_status)
constexpr int kOk = 0;
constexpr int kNotFound = 4;
constexpr int kNoData = 5;
constexpr int kPermissionDenied = 6;
// uhttpd's JSON-RPC error for a call the session may not make
constexpr int kAccessDenied = -32002;

json object(std::initializer_list<std::pair<std::string, json>> members) {
  json out(jsoncons::json_object_arg);
  for (const auto& [name, value] : members) {
    out[name] = value;
  }
  return out;
}

json list(std::initializer_list<const char*> items) {
  json out(jsoncons::json_array_arg);
  for (const auto* item : items) {
    out.push_back(item);
  }
  return out;
}

std::string fingerprint(httplib::tls::session_t session) {
  auto* const certificate = httplib::tls::get_peer_cert(session);
  std::vector<unsigned char> der;
  httplib::tls::get_cert_der(certificate, der);
  httplib::tls::free_cert(certificate);
  const std::string hex = util::toHex(
      util::sha256(std::string_view(reinterpret_cast<const char*>(der.data()), der.size())));
  std::string out;
  for (std::size_t i = 0; i < hex.size(); ++i) {
    if (i != 0 && i % 2 == 0) {
      out.push_back(':');
    }
    out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(hex[i]))));
  }
  return out;
}

std::string upper(std::string text) {
  std::ranges::transform(text, text.begin(),
                         [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
  return text;
}

}  // namespace

struct Router::Connection {
  httplib::SSLClient client;
  std::string seen;  // the router's fingerprint, once it has shown a certificate

  explicit Connection(const Endpoint& endpoint) : client(endpoint.address, endpoint.port) {
    client.set_connection_timeout(endpoint.timeout);
    // A ping on the router takes up to a second.
    client.set_read_timeout(endpoint.timeout + std::chrono::seconds(2));
    client.set_keep_alive(true);
    // Many small calls in a row: without this each waits about 40 ms.
    client.set_tcp_nodelay(true);
    // The router's certificate is self-signed: trust exactly the pinned one.
    // This runs before anything is sent.
    client.set_session_verifier(
        [this, pinned = upper(endpoint.certificateSha256)](httplib::tls::session_t session) {
          seen = fingerprint(session);
          return seen == pinned ? httplib::SSLVerifierResponse::CertificateAccepted
                                : httplib::SSLVerifierResponse::CertificateRejected;
        });
  }
};

Router::Router(Endpoint endpoint, std::string session)
    : endpoint_(std::move(endpoint)),
      session_(std::move(session)),
      connection_(std::make_unique<Connection>(endpoint_)) {}

Router::Router(Endpoint endpoint, const std::string& user, const std::string& password)
    : Router(std::move(endpoint), std::string(kNoSession)) {
  const auto login =
      tryCall("session", "login", object({{"username", user}, {"password", password}}));
  if (!login) {
    throw RouterError(RouterError::Kind::kDenied, "the router refused the login for " + user);
  }
  session_ = login->at("ubus_rpc_session").as<std::string>();
}

Router::~Router() = default;

// The call's data; nullopt if the router has no such thing.
std::optional<json> Router::tryCall(const std::string& object_, const std::string& method,
                                    json arguments) {
  using Kind = RouterError::Kind;
  json params(jsoncons::json_array_arg);
  params.push_back(session_);
  params.push_back(object_);
  params.push_back(method);
  params.push_back(std::move(arguments));
  const json request =
      object({{"jsonrpc", "2.0"}, {"id", 1}, {"method", "call"}, {"params", params}});
  const auto response = connection_->client.Post("/ubus", request.to_string(), "application/json");
  if (response.error() == httplib::Error::SSLServerVerification) {
    throw RouterError(Kind::kUntrusted,
                      (endpoint_.certificateSha256.empty()
                           ? "no trusted certificate yet. If this is your router, set "
                             "router.certificate_sha256 to "
                           : "the router's certificate isn't the trusted one. It's now ") +
                          connection_->seen);
  }
  if (!response) {
    throw RouterError(Kind::kUnreachable, "no answer from " + endpoint_.address + ": " +
                                              httplib::to_string(response.error()));
  }

  const std::string what = object_ + " " + method;
  try {
    const json reply = json::parse(response->body);
    if (reply.contains("error")) {
      const bool denied = reply.at("error").at("code").as<int>() == kAccessDenied;
      throw RouterError(denied ? Kind::kDenied : Kind::kFailed,
                        what + ": " + reply.at("error").at("message").as<std::string>());
    }
    const json& result = reply.at("result");
    switch (const int code = result.at(0).as<int>()) {
      case kOk:
        return result.size() > 1 ? result.at(1) : json(jsoncons::json_object_arg);
      case kNotFound:
      case kNoData:
        return std::nullopt;
      case kPermissionDenied:
        // How a login with a wrong password ends.
        if (method == "login") {
          return std::nullopt;
        }
        throw RouterError(Kind::kDenied, what + ": permission denied");
      default:
        throw RouterError(Kind::kFailed, what + ": ubus error " + std::to_string(code));
    }
  } catch (const jsoncons::json_exception&) {
    throw RouterError(Kind::kUnreachable,
                      endpoint_.address + " doesn't answer like an OpenWrt router");
  }
}

json Router::call(const std::string& object_, const std::string& method, json arguments) {
  auto data = tryCall(object_, method, std::move(arguments));
  if (!data) {
    throw RouterError(RouterError::Kind::kFailed, object_ + " " + method + ": not found");
  }
  return *std::move(data);
}

std::string Router::version() {
  return call("system", "board", object({})).at("release").at("description").as<std::string>();
}

UciState Router::readState() {
  UciState out;
  for (const auto& name : kPackages) {
    // A router without WiFi has no wireless package.
    if (const auto data = tryCall("uci", "get", object({{"config", name}}))) {
      out[name] = packageFromUbus(data->at("values"));
    }
  }
  return out;
}

void Router::stage(const Change& change) {
  json arguments = object({{"config", change.package}});
  if (!change.section.empty()) {
    arguments[change.kind == Change::Kind::kAdd ? "name" : "section"] = change.section;
  }
  if (change.kind == Change::Kind::kAdd) {
    arguments["type"] = change.type;
  }
  if (change.kind == Change::Kind::kRemoveOptions) {
    json names(jsoncons::json_array_arg);
    for (const auto& [name, value] : change.options) {
      names.push_back(name);
    }
    arguments["options"] = names;
  }
  if (change.kind == Change::Kind::kAdd || change.kind == Change::Kind::kSet) {
    json values(jsoncons::json_object_arg);
    for (const auto& [name, value] : change.options) {
      values[name] = toJson(value);
    }
    arguments["values"] = values;
  }
  const char* method = change.kind == Change::Kind::kAdd   ? "add"
                       : change.kind == Change::Kind::kSet ? "set"
                                                           : "delete";
  call("uci", method, std::move(arguments));
}

void Router::apply(const std::vector<Change>& changes, std::chrono::seconds timeout) {
  // Changes collect in this session until uci apply. Drop them if one fails,
  // or a later apply would take them along.
  std::set<std::string> touched;
  try {
    for (const auto& change : changes) {
      touched.insert(change.package);
      stage(change);
    }
    call("uci", "apply", object({{"rollback", true}, {"timeout", timeout.count()}}));
  } catch (const RouterError&) {
    for (const auto& package : touched) {
      try {
        tryCall("uci", "revert", object({{"config", package}}));
      } catch (const RouterError&) {
        break;  // the router is gone, and the session with it soon
      }
    }
    throw;
  }
}

void Router::confirm() { call("uci", "confirm", object({})); }

UplinkStatus Router::uplink() {
  UplinkStatus out;
  // Not "network.interface.<name> status": LuCI's access rules don't allow it.
  const json all = call("network.interface", "dump", object({}));
  for (const auto& interface : all.at("interface").array_range()) {
    if (interface.at("interface").as<std::string>() != kUplinkInterface) {
      continue;
    }
    out.up = interface.at("up").as<bool>();
    if (!out.up) {
      continue;
    }
    const json& addresses = interface.at("ipv4-address");
    out.address = addresses.empty() ? "" : addresses[0].at("address").as<std::string>();
    const json device = call("network.device", "status",
                             object({{"name", interface.at("l3_device").as<std::string>()}}));
    out.receivedBytes = device.at("statistics").at("rx_bytes").as<std::int64_t>();
    out.sentBytes = device.at("statistics").at("tx_bytes").as<std::int64_t>();
  }
  return out;
}

int Router::leaseCount() {
  return static_cast<int>(call("luci-rpc", "getDHCPLeases", object({})).at("dhcp_leases").size());
}

bool Router::ping(const std::string& host) {
  json arguments = list({"-c", "1", "-W", "1"});
  arguments.push_back(host);
  const json result =
      call("file", "exec", object({{"command", "/bin/ping"}, {"params", arguments}}));
  return result.at("code").as<int>() == 0;
}

}  // namespace gompeifield::fieldradio
