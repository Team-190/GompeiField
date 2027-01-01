#include "gompeifield/fieldradio/uci.hpp"

#include <algorithm>
#include <set>

namespace gompeifield::fieldradio {
namespace {

std::string toString(const Value& value) {
  if (const auto* text = std::get_if<std::string>(&value)) {
    return "'" + *text + "'";
  }
  std::string out;
  for (const auto& item : std::get<std::vector<std::string>>(value)) {
    out += (out.empty() ? "'" : " '") + item + "'";
  }
  return out;
}

std::string toString(const Options& options) {
  std::string out;
  for (const auto& [name, value] : options) {
    out += (out.empty() ? "" : ", ") + name + "=" + (name == "key" ? "(hidden)" : toString(value));
  }
  return out;
}

void diffPackage(const std::string& package, const Package& current, const Package& wanted,
                 std::vector<Change>& removals, std::vector<Change>& rest) {
  std::set<std::string> matched;  // sections of `current` that stay

  for (const auto& [name, want] : wanted) {
    if (want.anonymous) {
      const auto same = std::ranges::find_if(current, [&](const auto& entry) {
        return entry.second == want && !matched.contains(entry.first);
      });
      if (same != current.end()) {
        matched.insert(same->first);
      } else {
        rest.push_back({Change::Kind::kAdd, package, "", want.type, want.options});
      }
      continue;
    }
    const auto found = current.find(name);
    if (found == current.end() || found->second.type != want.type) {
      rest.push_back({Change::Kind::kAdd, package, name, want.type, want.options});
      continue;
    }
    matched.insert(name);
    const Options& have = found->second.options;
    Options remove;
    for (const auto& [option, value] : have) {
      if (!want.options.contains(option)) {
        remove.emplace(option, value);
      }
    }
    Options set;
    for (const auto& [option, value] : want.options) {
      const auto old = have.find(option);
      if (old == have.end() || old->second != value) {
        set.emplace(option, value);
      }
    }
    if (!remove.empty()) {
      removals.push_back({Change::Kind::kRemoveOptions, package, name, "", remove});
    }
    if (!set.empty()) {
      rest.push_back({Change::Kind::kSet, package, name, "", set});
    }
  }

  for (const auto& [name, section] : current) {
    if (!matched.contains(name)) {
      removals.push_back({Change::Kind::kRemoveSection, package, name, section.type, {}});
    }
  }
}

}  // namespace

std::vector<Change> diff(const UciState& current, const UciState& wanted) {
  static const Package none;
  const auto package = [](const UciState& state, const std::string& name) -> const Package& {
    const auto found = state.find(name);
    return found == state.end() ? none : found->second;
  };
  std::vector<Change> changes;
  std::vector<Change> rest;
  for (const auto& name : kPackages) {
    diffPackage(name, package(current, name), package(wanted, name), changes, rest);
  }
  changes.insert(changes.end(), rest.begin(), rest.end());
  return changes;
}

std::string describe(const Change& change) {
  const std::string where =
      change.package + "." + (change.section.empty() ? "(unnamed)" : change.section);
  switch (change.kind) {
    case Change::Kind::kAdd:
      return "add " + where + " (" + change.type + "): " + toString(change.options);
    case Change::Kind::kSet:
      return "set " + where + ": " + toString(change.options);
    case Change::Kind::kRemoveOptions:
      return "clear " + where + ": " + toString(change.options);
    case Change::Kind::kRemoveSection:
      return "remove " + where + " (" + change.type + ")";
  }
  return {};  // LCOV_EXCL_LINE: all four are above
}

Package packageFromUbus(const json& values) {
  Package out;
  for (const auto& entry : values.object_range()) {
    Section section;
    for (const auto& option : entry.value().object_range()) {
      const std::string name(option.key());
      if (name == ".type") {
        section.type = option.value().as<std::string>();
      } else if (name == ".anonymous") {
        section.anonymous = option.value().as<bool>();
      } else if (option.value().is_array()) {
        section.options[name] = option.value().as<std::vector<std::string>>();
      } else if (!name.starts_with(".")) {
        section.options[name] = option.value().as<std::string>();
      }
    }
    out.emplace(entry.key(), std::move(section));
  }
  return out;
}

json toJson(const Value& value) {
  if (const auto* text = std::get_if<std::string>(&value)) {
    return json(*text);
  }
  json list(jsoncons::json_array_arg);
  for (const auto& item : std::get<std::vector<std::string>>(value)) {
    list.push_back(item);
  }
  return list;
}

json packageToUbus(const Package& package) {
  json out(jsoncons::json_object_arg);
  for (const auto& [name, section] : package) {
    json entry(jsoncons::json_object_arg);
    entry[".name"] = name;
    entry[".type"] = section.type;
    entry[".anonymous"] = section.anonymous;
    for (const auto& [option, value] : section.options) {
      entry[option] = toJson(value);
    }
    out[name] = std::move(entry);
  }
  return out;
}

}  // namespace gompeifield::fieldradio
