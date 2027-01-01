#pragma once

#include <filesystem>
#include <jsoncons/json.hpp>
#include <stdexcept>
#include <string>
#include <vector>

namespace gompeifield::fieldradio {

using json = jsoncons::json;

// Something the operator has to fix before the tool can work: a missing team,
// addresses that clash, no password. The tool keeps running and shows it.
class SetupError : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// The tool's config, joined with what it needs from the field config.
// config.schema.json has the meaning and default of each value.
struct Config {
  int team = 0;
  std::string ssid;

  std::string setupAddress;
  int port = 443;
  std::string user;
  std::string certificateSha256;

  int routerHost = 254;
  int hubHost = 250;
  std::string hubMac;
  int dhcpFirst = 20;
  int dhcpLast = 199;

  std::vector<std::string> radios;
  std::string country;
  bool allowWpa2 = false;

  std::vector<std::string> teamPorts;
  std::string uplinkPort;
  bool uplink = true;

  int confirmTimeoutS = 30;
  double pollIntervalS = 5;

  std::string routerPasswordRef;
  std::string wifiPasswordRef;

  // 10.TE.AM.<host>
  [[nodiscard]] std::string address(int host) const;
  [[nodiscard]] std::string routerAddress() const { return address(routerHost); }
};

// `config` has passed config.schema.json. Throws SetupError for what a schema
// can't check.
Config parseConfig(const json& config, const json& field);

// The password called `name` in secrets.json, an object of names and
// passwords only its owner may read. Throws SetupError.
std::string readSecret(const std::filesystem::path& file, const std::string& name);

}  // namespace gompeifield::fieldradio
