#include "gompeifield/util/files.hpp"

#include <fstream>
#include <sstream>
#include <system_error>

#include "gompeifield/util/crypto.hpp"

namespace gompeifield::util {

std::optional<std::string> readFile(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    return std::nullopt;
  }
  std::ostringstream out;
  out << in.rdbuf();
  return out.str();
}

bool writeFileAtomic(const std::filesystem::path& path, std::string_view contents,
                     std::string* error, FileAccess access) {
  const auto fail = [&](const std::string& message) {
    if (error != nullptr) {
      *error = message;
    }
    return false;
  };
  std::error_code ec;
  if (path.has_parent_path()) {
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) {
      return fail("can't create " + path.parent_path().string() + ": " + ec.message());
    }
  }
  auto temp = path;
  temp += ".tmp-" + randomToken(4);
  if (access == FileAccess::kOwnerOnly) {
    // Create it empty, lock it down, then fill it.
    {
      std::ofstream create(temp, std::ios::binary | std::ios::trunc);
    }
    std::filesystem::permissions(
        temp, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
        std::filesystem::perm_options::replace, ec);
    if (ec) {
      std::filesystem::remove(temp, ec);
      return fail("can't restrict " + temp.string());
    }
  }
  {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    if (!out) {
      return fail("can't write " + temp.string());
    }
    out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    out.flush();
    if (!out) {
      std::filesystem::remove(temp, ec);
      return fail("write failed for " + temp.string());
    }
  }
  // rename() replaces an existing file on POSIX and (via MoveFileEx) on Windows.
  std::filesystem::rename(temp, path, ec);
  if (ec) {
    std::filesystem::remove(temp, ec);
    return fail("can't replace " + path.string() + ": " + ec.message());
  }
  return true;
}

}  // namespace gompeifield::util
