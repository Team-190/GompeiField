#pragma once

// Installed tool bundles, in <data-dir>/bundles:
//
//   <id>/state.json          {"current": "<folder>", "previous": "<folder>" | null}
//   <id>/<version>-<sha8>/   one unpacked bundle per version (current and previous)
//   .staging/                bundles being checked before they're installed
//
// Only the current and previous versions are kept, so an upgrade can always
// go back one step. Installing the same bundle twice reuses its folder.

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "gompeifield/hub/bundle.hpp"
#include "gompeifield/hub/registry.hpp"

namespace gompeifield::hub {

class BundleStore {
 public:
  explicit BundleStore(std::filesystem::path root);

  struct Versions {
    std::string current;                  // folder name
    std::optional<std::string> previous;  // folder name
  };

  struct Staged {
    std::filesystem::path dir;  // in .staging
    InstalledTool tool;         // loaded from `dir`
    std::string sha256;         // of the bundle
    std::string folder;         // where commit() puts it: <version>-<sha8>
  };
  struct StageResult {
    std::optional<Staged> staged;
    std::vector<bundle::Issue> issues;
  };

  // Unpacks and checks a bundle for `platform`, without installing it.
  StageResult stage(std::string_view archive, const manifest::ManifestLoader& loader,
                    std::string_view platform, const bundle::Limits& limits = {});
  // Drops a staged bundle.
  void discard(const Staged& staged);
  // Makes a staged bundle the current version (the old current becomes the
  // previous one; anything older is removed). Returns the tool as loaded
  // from its final folder.
  std::optional<InstalledTool> commit(Staged staged, const manifest::ManifestLoader& loader,
                                      std::string_view platform, std::string* error);
  // Swaps the current and previous versions. Returns the tool now current.
  std::optional<InstalledTool> swap(const std::string& id, const manifest::ManifestLoader& loader,
                                    std::string_view platform, std::string* error);
  // Removes every installed version of a tool.
  bool remove(const std::string& id, std::string* error);

  [[nodiscard]] std::optional<Versions> versions(const std::string& id) const;
  // The current version of each installed tool. Leftovers in .staging are
  // cleared.
  ScanResult scan(const manifest::ManifestLoader& loader, std::string_view platform);
  [[nodiscard]] const std::filesystem::path& root() const { return root_; }

 private:
  bool writeVersions(const std::string& id, const Versions& versions, std::string* error);
  void prune(const std::string& id, const Versions& keep);

  std::filesystem::path root_;
};

}  // namespace gompeifield::hub
