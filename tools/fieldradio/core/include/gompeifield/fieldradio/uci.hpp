#pragma once

// OpenWrt's settings (UCI) as data: packages ("network") of named sections of
// options, and the changes that turn one state into another.

#include <jsoncons/json.hpp>
#include <map>
#include <string>
#include <variant>
#include <vector>

namespace gompeifield::fieldradio {

using json = jsoncons::json;

using Value = std::variant<std::string, std::vector<std::string>>;
using Options = std::map<std::string, Value>;

struct Section {
  std::string type;
  Options options;
  // The router names these itself ("cfg030f15"), from their place in the
  // file, so the same name can later mean another section.
  bool anonymous = false;

  bool operator==(const Section&) const = default;
};

using Package = std::map<std::string, Section>;   // by section name
using UciState = std::map<std::string, Package>;  // by package name

// The packages the tool manages.
inline const std::vector<std::string> kPackages{"network", "wireless", "dhcp", "firewall"};

struct Change {
  enum class Kind { kAdd, kSet, kRemoveOptions, kRemoveSection };

  Kind kind;
  std::string package;
  std::string section;  // empty for a new anonymous one
  std::string type;     // kAdd
  Options options;      // kAdd and kSet; kRemoveOptions uses the names

  bool operator==(const Change&) const = default;
};

// What makes `current` equal to `wanted`, removals first. Anonymous sections
// match by content, not by name.
std::vector<Change> diff(const UciState& current, const UciState& wanted);

// One line per change, for people. Passwords are left out.
std::string describe(const Change& change);

// A package as `ubus call uci get` returns its "values", and back.
Package packageFromUbus(const json& values);
json packageToUbus(const Package& package);
json toJson(const Value& value);

}  // namespace gompeifield::fieldradio
