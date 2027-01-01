#pragma once

#include <string>

#include "gompeifield/fieldradio/config.hpp"
#include "gompeifield/fieldradio/uci.hpp"

namespace gompeifield::fieldradio {

// The interfaces the rendered network has, as the router knows them.
inline constexpr const char* kTeamInterface = "gf_team";
inline constexpr const char* kUplinkInterface = "gf_uplink";

// The router's whole wanted state in kPackages: one team on one bridge with
// the robot, and NAT to the uplink (docs/tools/field-radio.md, Profile A).
//
// The tool owns these packages, so anything else in them goes, except what
// describes the router itself, which is carried over from `current`: the
// loopback, global network settings, odhcpd, and each radio's hardware.
//
// Throws SetupError if the WiFi password can't work, or `current` lacks one of
// the config's radios.
UciState render(const Config& config, const std::string& wifiPassword, const UciState& current);

}  // namespace gompeifield::fieldradio
