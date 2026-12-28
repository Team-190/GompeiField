#pragma once

// Tool process control, the same interface on Linux and Windows
// (docs/ARCHITECTURE.md, Platform layer).
//
// Each child runs in its own group so everything it starts can be ended with
// it: a process group on Linux (plus PR_SET_PDEATHSIG, so the tool dies if the
// hub does), a Job Object with KILL_ON_JOB_CLOSE on Windows.

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace gompeifield::platform {

struct ProcessSpec {
  std::filesystem::path executable;
  std::vector<std::string> args;
  // Full environment for the child. See baseEnvironment().
  std::map<std::string, std::string> environment;
  std::filesystem::path workingDirectory;
};

enum class OutputStream { kStdout, kStderr };

class ChildProcess {
 public:
  // Called from reader threads, one call per line (without the newline).
  using OutputHandler = std::function<void(OutputStream, std::string line)>;
  // Called once, from the waiter thread, when the process exits. The code is
  // the exit status, or -signal on Linux when it was killed by a signal.
  using ExitHandler = std::function<void(int exitCode)>;

  // Starts the process. Returns nullptr and sets `error` if it can't start
  // (missing executable, bad working directory, ...).
  static std::unique_ptr<ChildProcess> spawn(const ProcessSpec& spec, OutputHandler onOutput,
                                             ExitHandler onExit, std::string* error);

  // Kills the process group if it's still running and joins the helper
  // threads. Don't destroy a ChildProcess from inside its own handlers.
  // LCOV_EXCL_START: GCC drops the call to an empty destructor
  virtual ~ChildProcess() = default;
  // LCOV_EXCL_STOP

  [[nodiscard]] virtual long pid() const = 0;
  [[nodiscard]] virtual bool running() const = 0;
  // Ends the process and everything in its group/job now. Safe to call more
  // than once and after exit.
  virtual void kill() = 0;

 protected:
  ChildProcess() = default;
};

// The variables the hub passes through to tools from its own environment
// (PATH, HOME/USERPROFILE, TEMP, SystemRoot, locale, ...). Everything else
// starts clean; the hub adds the GOMPEIFIELD_* variables on top.
std::map<std::string, std::string> baseEnvironment();

// True if a process with this id exists (used by tests and diagnostics).
bool processExists(long pid);

long currentProcessId();

// The platform name used in manifests: "linux-x86_64" or "windows-x86_64".
std::string_view platformName();

// Executable file name for this platform ("bin/tool" -> "bin/tool.exe" on Windows).
std::string executableName(std::string_view base);

}  // namespace gompeifield::platform
