#pragma once

// .gftool tool bundles: a zip with the tool's folder in it, gompeifield-tool.toml
// at the top (docs/ARCHITECTURE.md, Packaging; docs/TOOL-SDK.md, Bundles).
//
// The hub unpacks a bundle only after checking every entry: names must be
// relative, portable paths (no "..", no drive letters or backslashes, nothing
// Windows can't create), and there are no links, encrypted entries, duplicate
// names or more than Limits allow. A refused bundle leaves nothing behind.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "gompeifield/hub/registry.hpp"
#include "gompeifield/manifest/manifest.hpp"

namespace gompeifield::hub::bundle {

inline constexpr std::string_view kExtension = ".gftool";

struct Limits {
  std::uint64_t maxEntries = 20'000;
  std::uint64_t maxFileBytes = 1ull << 30;   // 1 GiB, after decompression
  std::uint64_t maxTotalBytes = 2ull << 30;  // 2 GiB, after decompression
};

// One reason a bundle is refused. `path` names the entry or manifest field it
// is about ("" for the bundle as a whole).
struct Issue {
  std::string path;
  std::string message;
};

// Why `name` (a zip entry name) can't be unpacked on every platform, or
// nullopt if it can.
std::optional<std::string> checkEntryName(std::string_view name);

// Unpacks `archive` into `dest`, which must not exist yet. On any issue,
// returns them and removes whatever it made. On Linux, the files under bin/
// and any marked executable in the zip are made executable.
std::vector<Issue> extract(std::string_view archive, const std::filesystem::path& dest,
                           const Limits& limits = {});

// Checks an unpacked tool folder as the hub would install it: the manifest
// loads, and every platform it lists has its entrypoint in the folder (and
// the tool runs on `platform`, if one is given). Returns the tool loaded for
// `platform` (or for the first platform it lists).
struct Checked {
  std::optional<InstalledTool> tool;
  std::vector<Issue> issues;
};
Checked checkToolDir(const std::filesystem::path& dir, const manifest::ManifestLoader& loader,
                     std::optional<std::string_view> platform);

// Zips every regular file under `dir` (sorted, forward slashes) into `out`.
// Hidden files and folders (starting with '.') are left out. Returns an error.
std::optional<std::string> pack(const std::filesystem::path& dir, const std::filesystem::path& out);

// Reads a whole file (bundles are read into memory: they're uploaded that way).
std::optional<std::string> readArchive(const std::filesystem::path& path, std::string* error);

// "<id>-<version>.gftool"
std::string fileName(const manifest::Manifest& manifest);

}  // namespace gompeifield::hub::bundle
