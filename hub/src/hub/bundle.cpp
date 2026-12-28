#include "gompeifield/hub/bundle.hpp"

#include <miniz.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <map>
#include <memory>

#include "gompeifield/util/files.hpp"

namespace gompeifield::hub::bundle {

namespace fs = std::filesystem;

namespace {

std::string lower(std::string_view text) {
  std::string out(text);
  std::transform(out.begin(), out.end(), out.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}

// Names Windows won't create, with or without an extension.
bool reservedOnWindows(std::string_view component) {
  static constexpr std::array<std::string_view, 22> kReserved = {
      "con",  "prn",  "aux",  "nul",  "com1", "com2", "com3", "com4", "com5", "com6", "com7",
      "com8", "com9", "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9"};
  const std::string stem = lower(component.substr(0, component.find('.')));
  return std::find(kReserved.begin(), kReserved.end(), stem) != kReserved.end();
}

struct Zip {
  mz_zip_archive archive{};
  bool open = false;
  ~Zip() {
    if (open) {
      mz_zip_reader_end(&archive);
    }
  }
  [[nodiscard]] std::string error() {
    return mz_zip_get_error_string(mz_zip_get_last_error(&archive));
  }
};

struct Sink {
  std::ofstream* out;
  std::uint64_t written = 0;
  std::uint64_t limit;
};

size_t writeChunk(void* opaque, mz_uint64 /*offset*/, const void* data, size_t size) {
  auto* sink = static_cast<Sink*>(opaque);
  if (sink->written + size > sink->limit) {
    return 0;  // stops the extraction
  }
  sink->out->write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
  sink->written += size;
  return sink->out->good() ? size : 0;
}

constexpr std::uint32_t kUnixTypeMask = 0170000;
constexpr std::uint32_t kUnixLink = 0120000;
constexpr std::uint32_t kUnixAnyExecute = 0111;
// The "made by" host in the high byte of version_made_by: 3 is Unix, whose
// mode is in the high 16 bits of the external attributes.
constexpr int kHostUnix = 3;

}  // namespace

std::optional<std::string> checkEntryName(std::string_view name) {
  if (name.empty()) {
    return "empty name";
  }
  if (name.size() > 1024) {
    return "name longer than 1024 characters";
  }
  for (const char c : name) {
    const auto u = static_cast<unsigned char>(c);
    if (u < 0x20 || u == 0x7f) {
      return "control character in the name";
    }
    if (c == '\\') {
      return "backslash in the name (zip names use '/')";
    }
    if (c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
      return std::string("character '") + c + "' isn't allowed in names on Windows";
    }
  }
  if (name.front() == '/') {
    return "absolute path";
  }
  std::string_view rest = name;
  if (rest.back() == '/') {
    rest.remove_suffix(1);  // a directory entry
  }
  while (true) {
    const auto slash = rest.find('/');
    const std::string_view component = rest.substr(0, slash);
    if (component.empty()) {
      return "empty path component ('//')";
    }
    if (component == "." || component == "..") {
      return "'.' or '..' in the path";
    }
    if (component.size() > 255) {
      return "path component longer than 255 characters";
    }
    if (component.back() == '.' || component.back() == ' ') {
      return "name ends in '.' or a space (Windows drops it)";
    }
    if (reservedOnWindows(component)) {
      return "'" + std::string(component) + "' is a reserved name on Windows";
    }
    if (slash == std::string_view::npos) {
      break;
    }
    rest.remove_prefix(slash + 1);
  }
  return std::nullopt;
}

std::vector<Issue> extract(std::string_view archive, const fs::path& dest, const Limits& limits) {
  std::vector<Issue> issues;
  std::error_code ec;
  if (fs::exists(dest, ec)) {
    return {{"", dest.string() + " already exists"}};
  }
  Zip zip;
  if (!mz_zip_reader_init_mem(&zip.archive, archive.data(), archive.size(), 0)) {
    return {{"", "not a zip archive (" + zip.error() + ")"}};
  }
  zip.open = true;

  const mz_uint count = mz_zip_reader_get_num_files(&zip.archive);
  if (count > limits.maxEntries) {
    return {{"", std::to_string(count) + " entries; at most " + std::to_string(limits.maxEntries) +
                     " are allowed"}};
  }

  struct Entry {
    mz_uint index;
    std::string name;
    bool directory;
    bool executable;
    std::uint64_t size;
  };
  std::vector<Entry> entries;
  std::map<std::string, std::string> seen;  // lower-cased name -> name
  std::uint64_t total = 0;
  for (mz_uint i = 0; i < count; ++i) {
    mz_zip_archive_file_stat stat{};
    // LCOV_EXCL_START: opening the archive already checked every entry
    if (!mz_zip_reader_file_stat(&zip.archive, i, &stat)) {
      issues.push_back({"", "can't read entry " + std::to_string(i) + ": " + zip.error()});
      continue;
    }
    // LCOV_EXCL_STOP
    const std::string name = stat.m_filename;
    if (const auto why = checkEntryName(name)) {
      issues.push_back({name, *why});
      continue;
    }
    if (stat.m_is_encrypted) {
      issues.push_back({name, "encrypted entries aren't supported"});
      continue;
    }
    if (!stat.m_is_supported) {
      issues.push_back({name, "uses a zip feature this hub can't read"});
      continue;
    }
    const bool unixHost = (stat.m_version_made_by >> 8) == kHostUnix;
    const std::uint32_t mode = unixHost ? stat.m_external_attr >> 16 : 0;
    if ((mode & kUnixTypeMask) == kUnixLink) {
      issues.push_back({name, "symbolic links aren't allowed"});
      continue;
    }
    std::string key = lower(name);
    // LCOV_EXCL_BR_LINE: checkEntryName() refused empty names
    if (!key.empty() && key.back() == '/') {
      key.pop_back();
    }
    if (const auto [it, inserted] = seen.emplace(key, name); !inserted && !stat.m_is_directory) {
      issues.push_back({name, "same name as '" + it->second +
                                  "' (names differing only in case "
                                  "can't both exist on Windows)"});
      continue;
    }
    if (stat.m_uncomp_size > limits.maxFileBytes) {
      issues.push_back({name, "larger than " + std::to_string(limits.maxFileBytes) + " bytes"});
      continue;
    }
    total += stat.m_uncomp_size;
    entries.push_back({i, name, static_cast<bool>(stat.m_is_directory),
                       (mode & kUnixAnyExecute) != 0, stat.m_uncomp_size});
  }
  if (total > limits.maxTotalBytes) {
    issues.push_back({"", "unpacks to " + std::to_string(total) + " bytes; at most " +
                              std::to_string(limits.maxTotalBytes) + " are allowed"});
  }
  // A file and a folder can't share a path (say "bin" and "bin/tool").
  std::map<std::string, std::string> fileNames;  // lower-cased -> name
  for (const auto& entry : entries) {
    if (!entry.directory) {
      fileNames.emplace(lower(entry.name), entry.name);
    }
  }
  for (const auto& entry : entries) {
    const std::string key = lower(entry.name);
    for (auto slash = key.find('/'); slash != std::string::npos; slash = key.find('/', slash + 1)) {
      if (const auto parent = fileNames.find(key.substr(0, slash)); parent != fileNames.end()) {
        issues.push_back({entry.name, "'" + parent->second + "' is a file, not a folder"});
        break;
      }
    }
  }
  if (!issues.empty()) {
    return issues;
  }

  const auto fail = [&](Issue issue) {
    fs::remove_all(dest, ec);
    return std::vector<Issue>{std::move(issue)};
  };
  fs::create_directories(dest, ec);
  if (ec) {
    return fail({"", "can't create " + dest.string() + ": " + ec.message()});
  }
  for (const auto& entry : entries) {
    const fs::path target = dest / fs::path(entry.name).relative_path();
    if (entry.directory) {
      fs::create_directories(target, ec);
      if (ec) {
        return fail({entry.name, "can't create folder: " + ec.message()});
      }
      continue;
    }
    fs::create_directories(target.parent_path(), ec);
    std::ofstream out(target, std::ios::binary | std::ios::trunc);
    if (!out) {
      return fail({entry.name, "can't write " + target.string()});
    }
    Sink sink{&out, 0, entry.size};
    if (!mz_zip_reader_extract_to_callback(&zip.archive, entry.index, writeChunk, &sink, 0)) {
      out.close();  // Windows can't delete an open file
      return fail({entry.name, "can't unpack: " + zip.error()});
    }
    out.close();
    if (!out) {
      return fail({entry.name, "can't write " + target.string()});
    }
#ifndef _WIN32
    const bool inBin = entry.name.starts_with("bin/");
    if (entry.executable || inBin) {
      fs::permissions(target,
                      fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec,
                      fs::perm_options::add, ec);
    }
#endif
  }
  return {};
}

Checked checkToolDir(const fs::path& dir, const manifest::ManifestLoader& loader,
                     std::optional<std::string_view> platform) {
  Checked result;
  const auto text = util::readFile(dir / kManifestFileName);
  if (!text) {
    result.issues.push_back(
        {std::string(kManifestFileName), "missing: a bundle has its manifest at the top"});
    return result;
  }
  auto loaded = loader.loadString(*text);
  if (!loaded.ok()) {
    for (const auto& issue : loaded.issues) {
      result.issues.push_back(
          {std::string(kManifestFileName) + (issue.path.empty() ? "" : ":" + issue.path),
           issue.message});
    }
    return result;
  }
  const auto& m = *loaded.manifest;
  for (const auto& [where, rel] : m.entrypoints) {
    std::error_code ec;
    if (!fs::is_regular_file(dir / fs::path(rel), ec)) {
      result.issues.push_back({rel, "entrypoint for " + where + " isn't in the bundle"});
    }
  }
  const std::string target = platform ? std::string(*platform) : m.platforms.front();
  if (m.entrypoints.find(target) == m.entrypoints.end()) {
    std::string listed;
    for (const auto& p : m.platforms) {
      listed += (listed.empty() ? "" : ", ") + p;
    }
    result.issues.push_back({std::string(kManifestFileName) + ":/run/platforms",
                             "tool '" + m.id + "' runs on " + listed + ", not " + target});
  }
  if (!result.issues.empty()) {
    return result;
  }
  std::vector<std::string> errors;
  result.tool = loadTool(dir, loader, target, errors);
  for (auto& error : errors) {
    // loadTool prefixes its messages with the manifest's path; the bundle's
    // own names read better.
    const std::string prefix = (dir / kManifestFileName).string() + ": ";
    // LCOV_EXCL_BR_LINE: every error of loadTool() has it today
    if (error.starts_with(prefix)) {
      error.erase(0, prefix.size());
    }
    result.issues.push_back({std::string(kManifestFileName), error});
  }
  return result;
}

std::optional<std::string> pack(const fs::path& dir, const fs::path& out) {
  std::error_code ec;
  if (!fs::is_directory(dir, ec)) {
    return dir.string() + " isn't a folder";
  }
  std::vector<std::pair<std::string, fs::path>> files;
  fs::path listing = dir;
  for (auto it = fs::recursive_directory_iterator(dir, ec);
       it != fs::recursive_directory_iterator(); it.increment(ec)) {
    const auto name = it->path().filename().string();
    // LCOV_EXCL_BR_LINE: a file in a folder always has a name
    if (!name.empty() && name.front() == '.') {
      if (it->is_directory()) {
        it.disable_recursion_pending();
      }
      continue;
    }
    if (it->is_symlink()) {
      return it->path().string() + " is a link; bundles can't hold links";
    }
    if (it->is_directory()) {
      listing = it->path();  // what increment() opens next
    }
    if (!it->is_regular_file()) {
      continue;
    }
    std::string rel = fs::relative(it->path(), dir, ec).generic_string();
    if (const auto why = checkEntryName(rel)) {
      return rel + ": " + *why;
    }
    files.emplace_back(std::move(rel), it->path());
  }
  // A folder that can't be opened ends the loop, as if it were the last one.
  if (ec) {
    return "can't list " + listing.string() + ": " + ec.message();
  }
  std::sort(files.begin(), files.end());

  mz_zip_archive zip{};
  // LCOV_EXCL_START: only fails out of memory
  if (!mz_zip_writer_init_heap(&zip, 0, 0)) {
    return "can't start the archive";
  }
  // LCOV_EXCL_STOP
  const auto cleanup = [&](std::string error) -> std::optional<std::string> {
    mz_zip_writer_end(&zip);
    return error;
  };
  for (const auto& [rel, path] : files) {
    const auto contents = util::readFile(path);
    if (!contents) {
      return cleanup("can't read " + path.string());
    }
    // A fixed time (2000-01-01), so packing the same files gives the same
    // bytes: the hub tells bundles apart by their hash.
    MZ_TIME_T fixed = 946684800;
    // LCOV_EXCL_BR_LINE: only fails out of memory
    if (!mz_zip_writer_add_mem_ex_v2(&zip, rel.c_str(), contents->data(), contents->size(), nullptr,
                                     0, static_cast<mz_uint>(MZ_DEFAULT_LEVEL), 0, 0, &fixed,
                                     nullptr, 0, nullptr, 0)) {
      // LCOV_EXCL_START: only fails out of memory
      return cleanup("can't add " + rel + ": " +
                     mz_zip_get_error_string(mz_zip_get_last_error(&zip)));
    }
    // LCOV_EXCL_STOP
  }
  void* data = nullptr;
  size_t size = 0;
  if (!mz_zip_writer_finalize_heap_archive(&zip, &data, &size)) {
    return cleanup("can't finish the archive");  // LCOV_EXCL_LINE: only fails out of memory
  }
  // The finished buffer is ours now: miniz no longer frees it.
  const std::string bytes(static_cast<const char*>(data), size);
  mz_free(data);
  mz_zip_writer_end(&zip);
  std::string error;
  if (!util::writeFileAtomic(out, bytes, &error)) {
    return "can't write " + out.string() + ": " + error;
  }
  return std::nullopt;
}

std::optional<std::string> readArchive(const fs::path& path, std::string* error) {
  auto contents = util::readFile(path);
  if (!contents && error != nullptr) {
    *error = "can't read " + path.string();
  }
  return contents;
}

std::string fileName(const manifest::Manifest& manifest) {
  return manifest.id + "-" + manifest.version + std::string(kExtension);
}

}  // namespace gompeifield::hub::bundle
