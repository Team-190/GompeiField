#include "gompeifield/hub/registry.hpp"

#include <algorithm>
#include <set>

#include "gompeifield/util/crypto.hpp"
#include "gompeifield/util/files.hpp"

namespace gompeifield::hub {

namespace fs = std::filesystem;

std::optional<InstalledTool> loadTool(const fs::path& toolDir,
                                      const manifest::ManifestLoader& loader,
                                      std::string_view platform, std::vector<std::string>& errors) {
  const fs::path manifestPath = toolDir / kManifestFileName;
  const auto text = util::readFile(manifestPath);
  if (!text) {
    errors.push_back(manifestPath.string() + ": can't read file");
    return std::nullopt;
  }
  auto loaded = loader.loadString(*text);
  if (!loaded.ok()) {
    std::string description = loaded.describe(manifestPath.string());
    // LCOV_EXCL_BR_LINE: an error always has a description
    while (!description.empty() && description.back() == '\n') {
      description.pop_back();
    }
    errors.push_back(description);
    return std::nullopt;
  }
  manifest::Manifest& m = *loaded.manifest;
  const std::string where = manifestPath.string() + ": ";

  const auto entry = m.entrypoints.find(std::string(platform));
  if (entry == m.entrypoints.end()) {
    errors.push_back(where + "tool '" + m.id + "' doesn't support " + std::string(platform));
    return std::nullopt;
  }

  const auto loadJson = [&](std::string_view key, jsoncons::json& out) -> bool {
    const std::string rel = m.json["config"][std::string(key)].as<std::string>();
    const fs::path path = toolDir / fs::path(rel);
    const auto contents = util::readFile(path);
    if (!contents) {
      errors.push_back(where + "config." + std::string(key) + ": can't read " + path.string());
      return false;
    }
    try {
      out = jsoncons::json::parse(*contents);
    } catch (const std::exception& e) {
      errors.push_back(where + "config." + std::string(key) + ": " + path.string() +
                       " isn't valid JSON: " + e.what());
      return false;
    }
    return true;
  };

  jsoncons::json schemaJson;
  jsoncons::json defaults;
  if (!loadJson("schema", schemaJson) || !loadJson("default", defaults)) {
    return std::nullopt;
  }
  std::optional<util::JsonSchema> schema;
  try {
    schema.emplace(schemaJson);
  } catch (const std::exception& e) {
    errors.push_back(where + "config.schema: " + e.what());
    return std::nullopt;
  }
  if (const auto issues = schema->validate(defaults); !issues.empty()) {
    std::string message = where + "config.default doesn't pass config.schema:";
    for (const auto& issue : issues) {
      message +=
          " " + (issue.path.empty() ? std::string("/") : issue.path) + ": " + issue.message + ";";
    }
    message.pop_back();
    errors.push_back(message);
    return std::nullopt;
  }

  std::map<std::string, util::JsonSchema> actionParams;
  if (m.json.contains("actions")) {
    for (const auto& action : m.json["actions"].array_range()) {
      const auto id = action["id"].as<std::string>();
      jsoncons::json params =
          action.contains("params") ? action["params"] : jsoncons::json::object();
      try {
        actionParams.emplace(id, util::JsonSchema(params));
      } catch (const std::exception& e) {
        errors.push_back(where + "actions." + id + ".params: " + e.what());
        return std::nullopt;
      }
    }
  }

  std::error_code ec;
  fs::path dir = fs::absolute(toolDir, ec);
  if (ec) {
    dir = toolDir;  // LCOV_EXCL_LINE: only fails without a working directory
  }
  const auto digest = util::sha256(*text);
  InstalledTool tool{std::move(m),
                     dir,
                     (dir / fs::path(entry->second)).lexically_normal(),
                     util::toHex(digest),
                     std::move(*schema),
                     std::move(defaults),
                     std::move(actionParams),
                     std::move(schemaJson)};
  return tool;
}

ScanResult scanTools(const fs::path& toolsDir, const manifest::ManifestLoader& loader,
                     std::string_view platform) {
  return scanTools(std::vector<fs::path>{toolsDir}, loader, platform);
}

ScanResult scanTools(const std::vector<fs::path>& toolsDirs, const manifest::ManifestLoader& loader,
                     std::string_view platform) {
  ScanResult result;
  std::vector<fs::path> dirs;
  for (const auto& toolsDir : toolsDirs) {
    std::error_code ec;
    if (!fs::is_directory(toolsDir, ec)) {
      result.errors.push_back(toolsDir.string() + ": not a directory");
      continue;
    }
    std::vector<fs::path> here;
    for (const auto& entry : fs::directory_iterator(toolsDir, ec)) {
      if (entry.is_directory() && fs::exists(entry.path() / kManifestFileName)) {
        here.push_back(entry.path());
      }
    }
    std::sort(here.begin(), here.end());
    dirs.insert(dirs.end(), here.begin(), here.end());
  }

  std::map<std::string, fs::path> seen;
  for (const auto& dir : dirs) {
    auto tool = loadTool(dir, loader, platform, result.errors);
    if (!tool) {
      continue;
    }
    const auto [it, inserted] = seen.emplace(tool->manifest.id, dir);
    if (!inserted) {
      result.errors.push_back((dir / kManifestFileName).string() + ": tool id '" +
                              tool->manifest.id + "' is already used by " + it->second.string());
      continue;
    }
    result.tools.push_back(std::move(*tool));
  }
  std::sort(
      result.tools.begin(), result.tools.end(),
      [](const InstalledTool& a, const InstalledTool& b) { return a.manifest.id < b.manifest.id; });
  return result;
}

}  // namespace gompeifield::hub
