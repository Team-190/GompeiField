#include "gompeifield/sdk/manifest.hpp"

#include <toml++/toml.hpp>

#include "gompeifield/sdk/errors.hpp"
#include "gompeifield/util/crypto.hpp"
#include "gompeifield/util/files.hpp"

namespace gompeifield::sdk {

std::string resolveTopic(const std::string& toolId, std::string_view topic) {
  if (!topic.empty() && topic.front() == '/') {
    return std::string(topic);
  }
  return "/GompeiField/" + toolId + "/" + std::string(topic);
}

namespace {

std::map<std::string, std::string> topics(const toml::table& doc, std::string_view key,
                                          const std::string& id) {
  std::map<std::string, std::string> out;
  const auto* list = doc["nt"][key].as_array();
  if (list == nullptr) {
    return out;
  }
  for (const auto& item : *list) {
    const auto* entry = item.as_table();
    if (entry == nullptr) {
      continue;
    }
    const auto topic = (*entry)["topic"].value<std::string>();
    const auto type = (*entry)["type"].value<std::string>();
    if (topic && type) {
      out[resolveTopic(id, *topic)] = *type;
    }
  }
  return out;
}

}  // namespace

ManifestInfo ManifestInfo::load(const std::filesystem::path& file) {
  const auto text = util::readFile(file);
  if (!text) {
    throw SdkError("can't read the manifest " + file.string() +
                   " (the hub starts tools in their install directory)");
  }
  toml::table doc;
  try {
    doc = toml::parse(*text, file.string());
  } catch (const toml::parse_error& e) {
    throw SdkError("can't parse " + file.string() + ": " + std::string(e.description()));
  }
  ManifestInfo info;
  info.id = doc["tool"]["id"].value_or(std::string());
  if (info.id.empty()) {
    throw SdkError(file.string() + " has no tool.id");
  }
  info.sha256 = util::toHex(util::sha256(*text));
  info.publishes = topics(doc, "publishes", info.id);
  info.subscribes = topics(doc, "subscribes", info.id);
  if (const auto* actions = doc["actions"].as_array()) {
    for (const auto& item : *actions) {
      if (const auto* entry = item.as_table()) {
        if (const auto id = (*entry)["id"].value<std::string>()) {
          info.actions.insert(*id);
        }
      }
    }
  }
  return info;
}

}  // namespace gompeifield::sdk
