#include "gompeifield/hub/bundle_store.hpp"

#include <algorithm>
#include <jsoncons/json.hpp>

#include "gompeifield/util/crypto.hpp"
#include "gompeifield/util/files.hpp"

namespace gompeifield::hub {

namespace fs = std::filesystem;

namespace {

constexpr std::string_view kStaging = ".staging";
constexpr std::string_view kState = "state.json";

}  // namespace

BundleStore::BundleStore(fs::path root) : root_(std::move(root)) {}

BundleStore::StageResult BundleStore::stage(std::string_view archive,
                                            const manifest::ManifestLoader& loader,
                                            std::string_view platform,
                                            const bundle::Limits& limits) {
  StageResult result;
  std::error_code ec;
  const fs::path staging = root_ / kStaging;
  fs::create_directories(staging, ec);
  const fs::path dir = staging / util::randomToken(8);
  result.issues = bundle::extract(archive, dir, limits);
  if (!result.issues.empty()) {
    return result;
  }
  auto checked = bundle::checkToolDir(dir, loader, platform);
  if (!checked.tool) {
    result.issues = std::move(checked.issues);
    fs::remove_all(dir, ec);
    return result;
  }
  const auto digest = util::sha256(archive);
  std::string sha = util::toHex(digest);
  std::string folder = checked.tool->manifest.version + "-" + sha.substr(0, 8);
  if (const auto why = bundle::checkEntryName(folder);
      why || folder.find('/') != std::string::npos) {
    result.issues.push_back({std::string(kManifestFileName) + ":/tool/version",
                             "can't be used as a folder name: " + (why ? *why : "has a '/'")});
    fs::remove_all(dir, ec);
    return result;
  }
  result.staged = Staged{dir, std::move(*checked.tool), std::move(sha), std::move(folder)};
  return result;
}

void BundleStore::discard(const Staged& staged) {
  std::error_code ec;
  fs::remove_all(staged.dir, ec);
}

std::optional<InstalledTool> BundleStore::commit(Staged staged,
                                                 const manifest::ManifestLoader& loader,
                                                 std::string_view platform, std::string* error) {
  const std::string id = staged.tool.manifest.id;
  const fs::path toolRoot = root_ / id;
  const fs::path target = toolRoot / staged.folder;
  std::error_code ec;
  fs::create_directories(toolRoot, ec);
  if (fs::exists(target, ec)) {
    discard(staged);  // the same bundle is already here
  } else {
    fs::rename(staged.dir, target, ec);
    if (ec) {
      if (error != nullptr) {
        *error = "can't move the bundle into " + target.string() + ": " + ec.message();
      }
      discard(staged);
      return std::nullopt;
    }
  }

  Versions next{staged.folder, std::nullopt};
  if (const auto old = versions(id)) {
    next.previous = old->current == staged.folder ? old->previous : old->current;
  }
  std::vector<std::string> errors;
  auto tool = loadTool(target, loader, platform, errors);
  if (!tool) {
    if (error != nullptr) {
      // LCOV_EXCL_BR_LINE: loadTool() always says why
      *error = errors.empty() ? "can't load the installed bundle" : errors.front();
    }
    return std::nullopt;
  }
  if (!writeVersions(id, next, error)) {
    return std::nullopt;
  }
  prune(id, next);
  return tool;
}

std::optional<InstalledTool> BundleStore::swap(const std::string& id,
                                               const manifest::ManifestLoader& loader,
                                               std::string_view platform, std::string* error) {
  const auto current = versions(id);
  if (!current || !current->previous) {
    if (error != nullptr) {
      *error = "no previous version of '" + id + "' to go back to";
    }
    return std::nullopt;
  }
  std::vector<std::string> errors;
  auto tool = loadTool(root_ / id / *current->previous, loader, platform, errors);
  if (!tool) {
    if (error != nullptr) {
      // LCOV_EXCL_BR_LINE: loadTool() always says why
      *error = errors.empty() ? "can't load the previous version" : errors.front();
    }
    return std::nullopt;
  }
  if (!writeVersions(id, {*current->previous, current->current}, error)) {
    return std::nullopt;
  }
  return tool;
}

bool BundleStore::remove(const std::string& id, std::string* error) {
  std::error_code ec;
  fs::remove_all(root_ / id, ec);
  if (ec && error != nullptr) {
    *error = "can't remove " + (root_ / id).string() + ": " + ec.message();
  }
  return !ec;
}

std::optional<BundleStore::Versions> BundleStore::versions(const std::string& id) const {
  const auto text = util::readFile(root_ / id / kState);
  if (!text) {
    return std::nullopt;
  }
  try {
    const auto state = jsoncons::json::parse(*text);
    Versions out;
    out.current = state.at("current").as<std::string>();
    if (state.contains("previous") && state["previous"].is_string()) {
      out.previous = state["previous"].as<std::string>();
    }
    return out;
  } catch (const std::exception&) {
    return std::nullopt;
  }
}

ScanResult BundleStore::scan(const manifest::ManifestLoader& loader, std::string_view platform) {
  ScanResult result;
  std::error_code ec;
  fs::remove_all(root_ / kStaging, ec);
  if (!fs::is_directory(root_, ec)) {
    return result;
  }
  for (const auto& entry : fs::directory_iterator(root_, ec)) {
    if (!entry.is_directory()) {
      continue;
    }
    const std::string id = entry.path().filename().string();
    const auto installed = versions(id);
    if (!installed) {
      result.errors.push_back(entry.path().string() + ": no readable " + std::string(kState) +
                              " (skipped)");
      continue;
    }
    auto tool = loadTool(entry.path() / installed->current, loader, platform, result.errors);
    if (!tool) {
      continue;
    }
    if (tool->manifest.id != id) {
      result.errors.push_back(entry.path().string() + ": holds tool '" + tool->manifest.id +
                              "' (skipped)");
      continue;
    }
    result.tools.push_back(std::move(*tool));
  }
  std::sort(
      result.tools.begin(), result.tools.end(),
      [](const InstalledTool& a, const InstalledTool& b) { return a.manifest.id < b.manifest.id; });
  return result;
}

bool BundleStore::writeVersions(const std::string& id, const Versions& v, std::string* error) {
  jsoncons::json state(jsoncons::json_object_arg);
  state["current"] = v.current;
  state["previous"] = v.previous ? jsoncons::json(*v.previous) : jsoncons::json::null();
  std::string why;
  if (!util::writeFileAtomic(root_ / id / kState, state.to_string() + "\n", &why)) {
    if (error != nullptr) {
      *error = "can't save " + (root_ / id / kState).string() + ": " + why;
    }
    return false;
  }
  return true;
}

void BundleStore::prune(const std::string& id, const Versions& keep) {
  std::error_code ec;
  for (const auto& entry : fs::directory_iterator(root_ / id, ec)) {
    const std::string name = entry.path().filename().string();
    if (!entry.is_directory() || name == keep.current ||
        (keep.previous && name == *keep.previous)) {
      continue;
    }
    // A folder still in use (Windows keeps running files locked) stays
    // until the next install.
    fs::remove_all(entry.path(), ec);
  }
}

}  // namespace gompeifield::hub
