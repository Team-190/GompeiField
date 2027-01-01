#include "gompeifield/fieldradio/config.hpp"

#include <algorithm>
#include <system_error>

#include "gompeifield/util/files.hpp"

namespace gompeifield::fieldradio {
namespace {

constexpr int kFirstFreeHost = 20;        // FRC gives .1 to .19 to robot devices and the field
constexpr int kFirstRadioDhcpHost = 200;  // the robot radio's own pool
constexpr int kLastRadioDhcpHost = 219;

const json& part(const json& object, const char* name) {
  static const json empty(jsoncons::json_object_arg);
  return object.contains(name) ? object.at(name) : empty;
}

std::vector<std::string> strings(const json& object, const char* name,
                                 const std::vector<std::string>& otherwise) {
  return object.contains(name) ? object.at(name).as<std::vector<std::string>>() : otherwise;
}

void requireFreeHost(int host, const char* name) {
  if (host < kFirstFreeHost || (host >= kFirstRadioDhcpHost && host <= kLastRadioDhcpHost)) {
    throw SetupError("addresses." + std::string(name) + " (" + std::to_string(host) +
                     ") is an address FRC uses: pick one from 20-199 or 220-254");
  }
}

void requireOutsidePool(int host, const char* name, const Config& config) {
  if (host >= config.dhcpFirst && host <= config.dhcpLast) {
    throw SetupError("addresses." + std::string(name) + " (" + std::to_string(host) +
                     ") is inside the DHCP pool");
  }
}

}  // namespace

std::string Config::address(int host) const {
  return "10." + std::to_string(team / 100) + "." + std::to_string(team % 100) + "." +
         std::to_string(host);
}

Config parseConfig(const json& config, const json& field) {
  Config out;
  const json noTeams(jsoncons::json_array_arg);
  const json& teams = field.contains("teams") ? field.at("teams") : noTeams;

  out.team = config.get_value_or<int>("team", 0);
  if (out.team == 0) {
    if (teams.size() != 1) {
      throw SetupError("the field config has " + std::to_string(teams.size()) +
                       " teams: set team in Field Radio's config");
    }
    out.team = teams[0].at("number").as<int>();
  }
  out.ssid = "GF-" + std::to_string(out.team);
  for (const auto& team : teams.array_range()) {
    if (team.at("number").as<int>() == out.team) {
      out.ssid = part(team, "network").get_value_or<std::string>("ssid", out.ssid);
    }
  }

  const json& router = part(config, "router");
  out.setupAddress = router.get_value_or<std::string>("setup_address", "192.168.1.1");
  out.port = router.get_value_or<int>("port", 443);
  out.user = router.get_value_or<std::string>("user", "root");
  out.routerPasswordRef = router.get_value_or<std::string>("password_ref", "router");
  out.certificateSha256 = router.get_value_or<std::string>("certificate_sha256", "");

  const json& addresses = part(config, "addresses");
  out.routerHost = addresses.get_value_or<int>("router_host", 254);
  out.hubHost = addresses.get_value_or<int>("hub_host", 250);
  out.hubMac = addresses.get_value_or<std::string>("hub_mac", "");
  out.dhcpFirst = addresses.get_value_or<int>("dhcp_first", 20);
  out.dhcpLast = addresses.get_value_or<int>("dhcp_last", 199);

  const json& wifi = part(config, "wifi");
  out.radios = strings(wifi, "radios", {"radio0", "radio1"});
  out.country = wifi.get_value_or<std::string>("country", "US");
  out.wifiPasswordRef = wifi.get_value_or<std::string>("password_ref", "wifi");
  out.allowWpa2 = wifi.get_value_or<bool>("allow_wpa2", false);

  const json& ports = part(config, "ports");
  out.teamPorts = strings(ports, "team", {"lan1", "lan2", "lan3", "lan4"});
  out.uplinkPort = ports.get_value_or<std::string>("uplink", "wan");
  out.uplink = config.get_value_or<std::string>("uplink", "ethernet") != "none";

  out.confirmTimeoutS = config.get_value_or<int>("confirm_timeout_s", 30);
  out.pollIntervalS = config.get_value_or<double>("poll_interval_s", 5);

  requireFreeHost(out.routerHost, "router_host");
  requireFreeHost(out.hubHost, "hub_host");
  requireFreeHost(out.dhcpFirst, "dhcp_first");
  requireFreeHost(out.dhcpLast, "dhcp_last");
  if (out.dhcpFirst > out.dhcpLast ||
      (out.dhcpFirst < kFirstRadioDhcpHost && out.dhcpLast >= kFirstRadioDhcpHost)) {
    throw SetupError("addresses.dhcp_first to dhcp_last has to stay within 20-199 or 220-254");
  }
  requireOutsidePool(out.routerHost, "router_host", out);
  requireOutsidePool(out.hubHost, "hub_host", out);
  if (out.routerHost == out.hubHost) {
    throw SetupError("addresses.router_host and hub_host are the same");
  }
  if (std::ranges::find(out.teamPorts, out.uplinkPort) != out.teamPorts.end()) {
    // It would put the venue's network on the robot network.
    throw SetupError("port " + out.uplinkPort + " is both a team port and the uplink");
  }
  return out;
}

std::string readSecret(const std::filesystem::path& file, const std::string& name) {
  const auto text = util::readFile(file);
  if (!text) {
    throw SetupError("no passwords: create " + file.string() +
                     R"( with {"router": "...", "wifi": "..."})");
  }
#ifndef _WIN32
  std::error_code ec;
  const auto others = std::filesystem::perms::group_all | std::filesystem::perms::others_all;
  if ((std::filesystem::status(file, ec).permissions() & others) != std::filesystem::perms::none) {
    throw SetupError("other users can read " + file.string() + ": chmod 600 it");
  }
#endif
  json secrets;
  try {
    secrets = json::parse(*text);
  } catch (const jsoncons::json_exception&) {
    // Not the parser's message, which could quote a password.
    throw SetupError(file.string() + " isn't valid JSON");
  }
  if (!secrets.is_object() || !secrets.contains(name) || !secrets.at(name).is_string()) {
    throw SetupError(file.string() + " has no password called \"" + name + "\"");
  }
  return secrets.at(name).as<std::string>();
}

}  // namespace gompeifield::fieldradio
