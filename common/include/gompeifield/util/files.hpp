#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace gompeifield::util {

// Whole file as bytes, or nullopt if it can't be read.
std::optional<std::string> readFile(const std::filesystem::path& path);

// Writes to a temporary file next to `path`, then renames it over `path`, so
// readers never see a half-written file. Creates parent directories.
// Returns false (and sets `error`) on failure.
// kOwnerOnly: on POSIX the file is mode 0600 before any data is written. On
// Windows it inherits the directory's ACL (keep the data dir private).
enum class FileAccess { kDefault, kOwnerOnly };

bool writeFileAtomic(const std::filesystem::path& path, std::string_view contents,
                     std::string* error = nullptr, FileAccess access = FileAccess::kDefault);

}  // namespace gompeifield::util
