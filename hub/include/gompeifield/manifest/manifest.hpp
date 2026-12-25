#pragma once

// Tool manifests (gompeifield-tool.toml): parsing, JSON Schema validation and
// the checks the schema can't express. See docs/TOOL-SDK.md.

#include <chrono>
#include <filesystem>
#include <jsoncons/json.hpp>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gompeifield::manifest {

enum class RestartPolicy { kOnFailure, kAlways, kNever };

std::string_view toString(RestartPolicy policy);

struct NtTopic {
  std::string topic;  // as written: relative to /GompeiField/<id>/ unless it starts with '/'
  std::string type;
};

struct Manifest {
  std::string id;
  std::string name;
  std::string version;
  std::string sdkVersion;

  std::vector<std::string> platforms;
  std::map<std::string, std::string> entrypoints;  // platform -> relative path
  std::vector<std::string> args;
  std::chrono::milliseconds startupTimeout{15'000};
  std::chrono::milliseconds shutdownTimeout{5'000};
  RestartPolicy restart = RestartPolicy::kOnFailure;
  // native: the entrypoint is run as it is. python: the hub runs it with
  // its Python runtime (HubOptions::python).
  bool pythonRuntime = false;

  std::vector<std::string> dependsOn;
  std::vector<NtTopic> publishes;
  std::vector<NtTopic> subscribes;

  // The whole validated manifest as JSON, for the API (ToolDetail.manifest).
  jsoncons::json json;
};

// The absolute NT4 topic name: "/GompeiField/<id>/<topic>", or the topic
// itself when it already starts with '/'.
std::string resolveTopic(const Manifest& manifest, const NtTopic& topic);

struct Issue {
  std::string path;  // JSON Pointer into the manifest ("" for the whole file)
  std::string message;
};

struct LoadResult {
  std::optional<Manifest> manifest;  // set only when there are no issues
  std::vector<Issue> issues;

  [[nodiscard]] bool ok() const { return manifest.has_value(); }
  // All issues, one per line, prefixed with the source name.
  [[nodiscard]] std::string describe(std::string_view sourceName) const;
};

class ManifestLoader {
 public:
  // Uses the manifest schema compiled into the hub (schemas/manifest.schema.json).
  ManifestLoader();
  // Uses the given JSON Schema text instead. Throws std::invalid_argument if
  // it isn't a valid schema.
  explicit ManifestLoader(std::string_view schemaJson);

  [[nodiscard]] LoadResult loadString(std::string_view tomlText) const;
  [[nodiscard]] LoadResult loadFile(const std::filesystem::path& path) const;

  struct Impl;  // compiled schema; defined in manifest.cpp

 private:
  std::shared_ptr<const Impl> impl_;
};

}  // namespace gompeifield::manifest
