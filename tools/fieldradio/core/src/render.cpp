#include "gompeifield/fieldradio/render.hpp"

namespace gompeifield::fieldradio {
namespace {

using List = std::vector<std::string>;

const Package& packageOf(const UciState& state, const std::string& name) {
  static const Package none;
  const auto found = state.find(name);
  return found == state.end() ? none : found->second;
}

// Copies the sections of these types that describe the router itself.
Package carryOver(const Package& current, const std::string& type) {
  Package out;
  for (const auto& [name, section] : current) {
    if (section.type == type) {
      out.emplace(name, section);
    }
  }
  return out;
}

Package renderNetwork(const Config& config, const Package& current) {
  Package out = carryOver(current, "globals");
  if (const auto loopback = current.find("loopback"); loopback != current.end()) {
    out.insert(*loopback);
  }
  out["gf_bridge"] = {"device",
                      {{"type", "bridge"},
                       {"name", "br-team"},
                       {"ports", config.teamPorts},
                       {"bridge_empty", "1"}}};
  // No IPv6 on the robot network: robots don't use it.
  out[kTeamInterface] = {"interface",
                         {{"device", "br-team"},
                          {"proto", "static"},
                          {"ipaddr", config.routerAddress()},
                          {"netmask", "255.255.255.0"}}};
  if (config.uplink) {
    out[kUplinkInterface] = {"interface", {{"device", config.uplinkPort}, {"proto", "dhcp"}}};
  }
  return out;
}

Package renderWireless(const Config& config, const std::string& password, const Package& current) {
  Package out = carryOver(current, "wifi-device");
  if (config.radios.empty()) {
    for (auto& [name, radio] : out) {
      radio.options["disabled"] = "1";
    }
    return out;
  }
  if (password.size() < 8 || password.size() > 63) {
    throw SetupError("the WiFi password has to be 8 to 63 characters long");
  }
  for (auto& [name, radio] : out) {
    radio.options["disabled"] = "1";  // unless the config names it, below
  }
  for (const auto& name : config.radios) {
    const auto radio = out.find(name);
    if (radio == out.end()) {
      throw SetupError("the router has no radio called " + name + ": check wifi.radios");
    }
    radio->second.options["disabled"] = "0";
    radio->second.options["country"] = config.country;
  }
  for (const auto& name : config.radios) {
    out["gf_" + name] = {"wifi-iface",
                         {{"device", name},
                          {"mode", "ap"},
                          {"network", kTeamInterface},
                          {"ssid", config.ssid},
                          {"encryption", config.allowWpa2 ? "sae-mixed" : "sae"},
                          {"key", password}}};
  }
  return out;
}

Package renderDhcp(const Config& config, const Package& current) {
  Package out = carryOver(current, "odhcpd");
  out["gf_dns"] = {"dnsmasq",
                   {{"domainneeded", "1"},
                    {"localise_queries", "1"},
                    {"rebind_protection", "1"},
                    {"local", "/gf.lan/"},
                    {"domain", "gf.lan"},
                    {"expandhosts", "1"},
                    // The robot radio may run DHCP on this network too. An
                    // authoritative server would refuse the addresses it gave.
                    {"authoritative", "0"},
                    {"leasefile", "/tmp/dhcp.leases"},
                    {"resolvfile", "/tmp/resolv.conf.d/resolv.conf.auto"},
                    {"localservice", "1"}}};
  out[kTeamInterface] = {"dhcp",
                         {{"interface", kTeamInterface},
                          {"start", std::to_string(config.dhcpFirst)},
                          {"limit", std::to_string(config.dhcpLast - config.dhcpFirst + 1)},
                          {"leasetime", "2h"},
                          {"dhcpv4", "server"},
                          {"dhcpv6", "disabled"},
                          {"ra", "disabled"}}};
  if (config.uplink) {
    out[kUplinkInterface] = {"dhcp", {{"interface", kUplinkInterface}, {"ignore", "1"}}};
  }
  out["gf_hub_name"] = {"domain",
                        {{"name", "gompeifield"}, {"ip", config.address(config.hubHost)}}};
  if (!config.hubMac.empty()) {
    out["gf_hub"] = {
        "host",
        {{"name", "gompeifield"}, {"mac", config.hubMac}, {"ip", config.address(config.hubHost)}}};
  }
  return out;
}

Package renderFirewall(const Config& config) {
  Package out;
  out["gf_defaults"] = {
      "defaults",
      {{"syn_flood", "1"}, {"input", "REJECT"}, {"output", "ACCEPT"}, {"forward", "REJECT"}}};
  out["gf_zone_team"] = {"zone",
                         {{"name", "team"},
                          {"network", List{kTeamInterface}},
                          {"input", "ACCEPT"},
                          {"output", "ACCEPT"},
                          {"forward", "ACCEPT"}}};
  if (!config.uplink) {
    return out;
  }
  out["gf_zone_uplink"] = {"zone",
                           {{"name", "uplink"},
                            {"network", List{kUplinkInterface}},
                            {"input", "REJECT"},
                            {"output", "ACCEPT"},
                            {"forward", "REJECT"},
                            {"masq", "1"},
                            {"mtu_fix", "1"}}};
  out["gf_team_uplink"] = {"forwarding", {{"src", "team"}, {"dest", "uplink"}}};
  out["gf_dhcp_renew"] = {"rule",
                          {{"name", "Allow-DHCP-Renew"},
                           {"src", "uplink"},
                           {"proto", "udp"},
                           {"dest_port", "68"},
                           {"target", "ACCEPT"},
                           {"family", "ipv4"}}};
  // The robot's gateway is its own radio, so it shouldn't come this way. This
  // holds even if something on it is set up wrong. It covers .1 to .19 except
  // .5, which a Driver Station may use.
  out["gf_robot_offline"] = {"rule",
                             {{"name", "Robot-No-Internet"},
                              {"src", "team"},
                              {"dest", "uplink"},
                              {"proto", "all"},
                              {"src_ip", List{config.address(0) + "/30", config.address(4) + "/32",
                                              config.address(6) + "/31", config.address(8) + "/29",
                                              config.address(16) + "/30"}},
                              {"target", "REJECT"},
                              {"family", "ipv4"}}};
  return out;
}

}  // namespace

UciState render(const Config& config, const std::string& wifiPassword, const UciState& current) {
  UciState out;
  out["network"] = renderNetwork(config, packageOf(current, "network"));
  out["wireless"] = renderWireless(config, wifiPassword, packageOf(current, "wireless"));
  out["dhcp"] = renderDhcp(config, packageOf(current, "dhcp"));
  out["firewall"] = renderFirewall(config);
  return out;
}

}  // namespace gompeifield::fieldradio
