#pragma once

// Finds installed tools: every <tools-dir>/<dir>/gompeifield-tool.toml.
// A tool that can't be used (bad manifest, wrong platform, missing or
// invalid config schema/default, duplicate id) is skipped with an error;
// the rest still load.

#include <filesystem>
#include <jsoncons/json.hpp>
#include <map>
#include <string>
#include <vector>

#include "gompeifield/manifest/manifest.hpp"
#include "gompeifield/util/json_schema.hpp"

namespace gompeifield::hub {

inline constexpr std::string_view kManifestFileName = "gompeifield-tool.toml";

struct InstalledTool {
  manifest::Manifest manifest;
  std::filesystem::path dir;         // the tool's install directory
  std::filesystem::path executable;  // entrypoint for this platform, absolute
  std::string manifestSha256;        // of the manifest file's bytes (checked at registration)
  util::JsonSchema configSchema;
  jsoncons::json defaultConfig;
  std::map<std::string, util::JsonSchema> actionParams;  // action id -> params schema
  jsoncons::json configSchemaJson;  // as written, for GET .../config/schema (the dashboard's form)
};

struct ScanResult {
  std::vector<InstalledTool> tools;  // sorted by id
  std::vector<std::string> errors;   // one line per skipped tool
};

ScanResult scanTools(const std::filesystem::path& toolsDir, const manifest::ManifestLoader& loader,
                     std::string_view platform);
// Several tools dirs (say, the packaged tools and the operator's own). An id
// may appear only once across all of them: the first dir listed wins.
ScanResult scanTools(const std::vector<std::filesystem::path>& toolsDirs,
                     const manifest::ManifestLoader& loader, std::string_view platform);

// Loads one tool directory. Returns nullopt and appends to `errors` on failure.
std::optional<InstalledTool> loadTool(const std::filesystem::path& toolDir,
                                      const manifest::ManifestLoader& loader,
                                      std::string_view platform, std::vector<std::string>& errors);

}  // namespace gompeifield::hub
