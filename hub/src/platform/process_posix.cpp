// Linux implementation of platform/process.hpp.

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>

#include "gompeifield/platform/process.hpp"

extern char** environ;

namespace gompeifield::platform {
namespace {

class PosixChildProcess final : public ChildProcess {
 public:
  PosixChildProcess(pid_t pid, int outFd, int errFd, OutputHandler onOutput, ExitHandler onExit)
      : pid_(pid), onOutput_(std::move(onOutput)), onExit_(std::move(onExit)) {
    readers_.emplace_back([this, outFd] { readLoop(outFd, OutputStream::kStdout); });
    readers_.emplace_back([this, errFd] { readLoop(errFd, OutputStream::kStderr); });
    waiter_ = std::thread([this] { waitLoop(); });
  }

  PosixChildProcess(const PosixChildProcess&) = delete;
  PosixChildProcess& operator=(const PosixChildProcess&) = delete;

  ~PosixChildProcess() override {
    kill();
    // LCOV_EXCL_BR_LINE: the constructor always starts it
    if (waiter_.joinable()) {
      waiter_.join();
    }
    stopReaders_ = true;
    for (auto& reader : readers_) {
      // LCOV_EXCL_BR_LINE: the constructor always starts them
      if (reader.joinable()) {
        reader.join();
      }
    }
  }

  [[nodiscard]] long pid() const override { return pid_; }

  [[nodiscard]] bool running() const override { return !exited_; }

  void kill() override {
    // The child called setpgid(0, 0), so its process group id is its pid.
    // Killing the group also ends anything it started that stayed in it.
    // After the leader has been reaped, members of the group can still exist
    // and keep the group id alive, so this stays safe to call.
    const std::lock_guard<std::mutex> lock(killMutex_);
    if (::killpg(pid_, SIGKILL) != 0 && errno == ESRCH && !exited_) {
      ::kill(pid_, SIGKILL);  // LCOV_EXCL_LINE: a race with the child starting up
    }
  }

 private:
  void waitLoop() {
    int status = 0;
    pid_t result = 0;
    do {
      result = ::waitpid(pid_, &status, 0);
      // LCOV_EXCL_BR_LINE: needs a signal at the right moment
    } while (result < 0 && errno == EINTR);

    int code = -1;
    if (result == pid_) {
      if (WIFEXITED(status)) {
        code = WEXITSTATUS(status);
        // LCOV_EXCL_BR_LINE: without WUNTRACED, it exited or was killed
      } else if (WIFSIGNALED(status)) {
        code = -WTERMSIG(status);
      }
    }
    exited_ = true;
    if (onExit_) {
      onExit_(code);
    }
  }

  void readLoop(int fd, OutputStream stream) {
    std::string pending;
    char buffer[4096];
    while (true) {
      pollfd pfd{fd, POLLIN, 0};
      const int ready = ::poll(&pfd, 1, 200);
      if (ready < 0 && errno == EINTR) {
        continue;  // LCOV_EXCL_LINE: needs a signal at the right moment
      }
      if (ready == 0) {
        if (stopReaders_) {
          break;  // grandchildren may hold the pipe open forever; stop anyway
        }
        continue;
      }
      const ssize_t n = ::read(fd, buffer, sizeof(buffer));
      if (n < 0 && errno == EINTR) {
        continue;  // LCOV_EXCL_LINE: needs a signal at the right moment
      }
      if (n <= 0) {
        break;
      }
      pending.append(buffer, static_cast<std::size_t>(n));
      std::size_t start = 0;
      for (std::size_t nl = pending.find('\n'); nl != std::string::npos;
           nl = pending.find('\n', start)) {
        std::string line = pending.substr(start, nl - start);
        if (!line.empty() && line.back() == '\r') {
          line.pop_back();
        }
        if (onOutput_) {
          onOutput_(stream, std::move(line));
        }
        start = nl + 1;
      }
      pending.erase(0, start);
    }
    if (!pending.empty() && onOutput_) {
      onOutput_(stream, std::move(pending));
    }
    ::close(fd);
  }

  pid_t pid_;
  OutputHandler onOutput_;
  ExitHandler onExit_;
  std::atomic<bool> exited_{false};
  std::atomic<bool> stopReaders_{false};
  std::mutex killMutex_;
  std::vector<std::thread> readers_;
  std::thread waiter_;
};

void closeFd(int& fd) {
  if (fd >= 0) {
    ::close(fd);
    fd = -1;
  }
}

}  // namespace

std::unique_ptr<ChildProcess> ChildProcess::spawn(const ProcessSpec& spec, OutputHandler onOutput,
                                                  ExitHandler onExit, std::string* error) {
  const auto fail = [&](const std::string& message) -> std::unique_ptr<ChildProcess> {
    if (error != nullptr) {
      *error = message;
    }
    return nullptr;
  };

  // Everything the child needs is prepared before fork(): after fork, in a
  // multithreaded process, the child may only use async-signal-safe calls.
  const std::string exe = spec.executable.string();
  const std::string cwd = spec.workingDirectory.string();
  std::vector<std::string> argStorage;
  argStorage.push_back(exe);
  argStorage.insert(argStorage.end(), spec.args.begin(), spec.args.end());
  std::vector<char*> argv;
  for (auto& arg : argStorage) {
    argv.push_back(arg.data());
  }
  argv.push_back(nullptr);
  std::vector<std::string> envStorage;
  for (const auto& [key, value] : spec.environment) {
    envStorage.push_back(key + "=" + value);
  }
  std::vector<char*> envp;
  for (auto& entry : envStorage) {
    envp.push_back(entry.data());
  }
  envp.push_back(nullptr);

  int outPipe[2] = {-1, -1};
  int errPipe[2] = {-1, -1};
  int execPipe[2] = {-1, -1};  // reports exec failure (errno) back to the parent
  if (::pipe2(outPipe, O_CLOEXEC) != 0 || ::pipe2(errPipe, O_CLOEXEC) != 0 ||
      ::pipe2(execPipe, O_CLOEXEC) != 0) {
    const std::string why = std::strerror(errno);
    for (int* p : {outPipe, errPipe, execPipe}) {
      closeFd(p[0]);
      closeFd(p[1]);
    }
    return fail("pipe failed: " + why);
  }

  const pid_t parent = ::getpid();
  const pid_t pid = ::fork();
  // LCOV_EXCL_START: fork only fails when the machine is out of processes
  if (pid < 0) {
    const std::string why = std::strerror(errno);
    for (int* p : {outPipe, errPipe, execPipe}) {
      closeFd(p[0]);
      closeFd(p[1]);
    }
    return fail("fork failed: " + why);
  }
  // LCOV_EXCL_STOP

  // LCOV_EXCL_BR_LINE: see "Parent." below
  if (pid == 0) {
    // Child. Async-signal-safe calls only from here on.
    ::setpgid(0, 0);
    ::prctl(PR_SET_PDEATHSIG, SIGKILL);
    if (::getppid() != parent) {
      ::_exit(127);  // LCOV_EXCL_LINE: the hub died between fork() and prctl()
    }
    sigset_t none;
    ::sigemptyset(&none);
    ::sigprocmask(SIG_SETMASK, &none, nullptr);
    ::signal(SIGPIPE, SIG_DFL);
    ::signal(SIGINT, SIG_DFL);
    ::signal(SIGTERM, SIG_DFL);

    const int devNull = ::open("/dev/null", O_RDONLY);
    // LCOV_EXCL_BR_LINE: every Linux has /dev/null
    if (devNull >= 0) {
      ::dup2(devNull, STDIN_FILENO);
    }
    ::dup2(outPipe[1], STDOUT_FILENO);
    ::dup2(errPipe[1], STDERR_FILENO);
    if (!cwd.empty() && ::chdir(cwd.c_str()) != 0) {
      const int err = errno;
      [[maybe_unused]] const auto written = ::write(execPipe[1], &err, sizeof(err));
      ::_exit(127);
    }
    ::execve(exe.c_str(), argv.data(), envp.data());
    const int err = errno;
    [[maybe_unused]] const auto written = ::write(execPipe[1], &err, sizeof(err));
    ::_exit(127);
  }

  // Parent.
  // LCOV_EXCL_START: Clang counts these as "before the if, minus the child", which is 0
  closeFd(outPipe[1]);
  closeFd(errPipe[1]);
  closeFd(execPipe[1]);

  int childErrno = 0;
  ssize_t n = 0;
  do {
    n = ::read(execPipe[0], &childErrno, sizeof(childErrno));
  } while (n < 0 && errno == EINTR);
  closeFd(execPipe[0]);
  // LCOV_EXCL_STOP

  if (n == static_cast<ssize_t>(sizeof(childErrno))) {
    // exec (or chdir) failed: reap the child and report why.
    int status = 0;
    ::waitpid(pid, &status, 0);
    closeFd(outPipe[0]);
    closeFd(errPipe[0]);
    return fail("can't start " + exe + ": " + std::strerror(childErrno));
  }

  return std::make_unique<PosixChildProcess>(pid, outPipe[0], errPipe[0], std::move(onOutput),
                                             std::move(onExit));
}

std::map<std::string, std::string> baseEnvironment() {
  static constexpr const char* kPassThrough[] = {
      "PATH", "HOME", "USER", "LOGNAME", "LANG", "LC_ALL", "LC_CTYPE", "TZ", "TMPDIR",
      "XDG_RUNTIME_DIR", "LD_LIBRARY_PATH",
      // NixOS development hosts: lets prebuilt binaries find their loader.
      "NIX_LD", "NIX_LD_LIBRARY_PATH"};
  std::map<std::string, std::string> env;
  for (const char* key : kPassThrough) {
    if (const char* value = std::getenv(key)) {
      env[key] = value;
    }
  }
  return env;
}

bool processExists(long pid) {
  if (pid <= 0) {
    return false;
  }
  if (::kill(static_cast<pid_t>(pid), 0) == 0) {
    // A zombie still "exists" for kill(); treat it as gone.
    char path[64];
    std::snprintf(path, sizeof(path), "/proc/%ld/stat", pid);
    // LCOV_EXCL_BR_LINE: fails only without /proc, or if the process just ended
    if (auto* f = std::fopen(path, "r")) {
      char state = 0;
      const int matched = std::fscanf(f, "%*d %*s %c", &state);
      std::fclose(f);
      // LCOV_EXCL_BR_LINE: /proc always has the state
      return !(matched == 1 && state == 'Z');
    }
    return true;  // LCOV_EXCL_LINE: only without /proc
  }
  return errno == EPERM;
}

long currentProcessId() { return static_cast<long>(::getpid()); }

std::string_view platformName() { return "linux-x86_64"; }

std::string executableName(std::string_view base) { return std::string(base); }

}  // namespace gompeifield::platform
