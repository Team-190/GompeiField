#pragma once

// Ways to make file operations fail in a test, for the error paths. They work
// for root too (CI's container runs as root), which plain permissions don't.
// POSIX only.

#ifndef _WIN32

#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include <csignal>
#include <filesystem>
#include <string>

namespace gompeifield::testing {

// While it lives, writing any byte to a file fails, as on a full disk.
// Creating, renaming and removing files still work.
class FullDisk {
 public:
  FullDisk() {
    ::getrlimit(RLIMIT_FSIZE, &before_);
    oldHandler_ = std::signal(SIGXFSZ, SIG_IGN);
    rlimit none = before_;
    none.rlim_cur = 0;
    ::setrlimit(RLIMIT_FSIZE, &none);
  }
  ~FullDisk() {
    ::setrlimit(RLIMIT_FSIZE, &before_);
    std::signal(SIGXFSZ, oldHandler_);
  }
  FullDisk(const FullDisk&) = delete;
  FullDisk& operator=(const FullDisk&) = delete;

 private:
  rlimit before_{};
  void (*oldHandler_)(int) = nullptr;
};

// While it lives, `path` has only these permissions, and the test isn't root.
class Restricted {
 public:
  Restricted(std::filesystem::path path, mode_t mode) : path_(std::move(path)) {
    ::chmod(path_.c_str(), mode);
    if (::geteuid() == 0) {
      wasRoot_ = ::seteuid(65534) == 0;  // nobody
    }
  }
  ~Restricted() {
    if (wasRoot_) {
      [[maybe_unused]] const int result = ::seteuid(0);
    }
    ::chmod(path_.c_str(), 0755);
  }
  Restricted(const Restricted&) = delete;
  Restricted& operator=(const Restricted&) = delete;

 private:
  std::filesystem::path path_;
  bool wasRoot_ = false;
};

// Makes a folder under `base` whose path is so long that nothing with a
// 250-character name fits in it.
inline std::filesystem::path deepFolder(std::filesystem::path base) {
  while (base.string().size() < 3700) {
    base /= std::string(200, 'd');
  }
  base /= std::string(3990 - base.string().size() - 1, 'd');
  std::filesystem::create_directories(base);
  return base;
}

}  // namespace gompeifield::testing

#endif  // _WIN32
