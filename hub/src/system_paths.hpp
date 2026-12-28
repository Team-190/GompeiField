#pragma once

// Where an installed hub keeps its config file, shared by gompeifieldd and
// the gompeifield CLI so commands run on the hub machine find it without
// flags.
//   Linux:   /etc/gompeifield/gompeifieldd.toml (the .deb's conffile)
//   Windows: <install dir>\etc\gompeifieldd.toml, next to bin\ (the MSI)
// A build run from the source tree has no such file, so callers fall back to
// their own defaults.

#include <filesystem>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string>
#endif

namespace gompeifield {

inline std::filesystem::path systemConfigPath() {
#ifdef _WIN32
  std::wstring buffer(MAX_PATH, L'\0');
  for (;;) {
    const DWORD n = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (n == 0) {
      return {};
    }
    if (n < buffer.size()) {
      buffer.resize(n);
      break;
    }
    buffer.resize(buffer.size() * 2);
  }
  return std::filesystem::path(buffer).parent_path().parent_path() / "etc" / "gompeifieldd.toml";
#else
  return "/etc/gompeifield/gompeifieldd.toml";
#endif
}

// The system config file if it exists, else empty.
inline std::filesystem::path installedConfig() {
  std::error_code ec;
  auto path = systemConfigPath();
  // LCOV_EXCL_BR_LINE: depends on what the machine has installed
  return !path.empty() && std::filesystem::is_regular_file(path, ec) ? path
                                                                     : std::filesystem::path();
}

}  // namespace gompeifield
