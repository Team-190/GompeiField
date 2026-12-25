#pragma once

#include <filesystem>
#include <map>
#include <set>
#include <string>

namespace gompeifield::sdk {

// The parts of gompeifield-tool.toml the SDK checks a tool against.
struct ManifestInfo {
  std::string id;
  std::string sha256;                             // of the file's bytes, as the hub computes it
  std::map<std::string, std::string> publishes;   // absolute topic -> NT type
  std::map<std::string, std::string> subscribes;  // absolute topic -> NT type
  std::set<std::string> actions;

  // Throws SdkError if the file can't be read or parsed.
  static ManifestInfo load(const std::filesystem::path& file);
};

// "/GompeiField/<id>/<topic>" for a relative topic; absolute ones unchanged.
std::string resolveTopic(const std::string& toolId, std::string_view topic);

}  // namespace gompeifield::sdk
