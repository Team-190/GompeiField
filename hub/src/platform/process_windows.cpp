// Windows implementation of platform/process.hpp.
//
// Each tool runs in its own Job Object with JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE:
// killing the job ends the tool and everything it started, and if the hub dies
// the handle closes and Windows ends the job for us. Only the pipe handles are
// inherited (PROC_THREAD_ATTRIBUTE_HANDLE_LIST), so concurrent spawns can't
// leak each other's handles.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cwchar>
#include <mutex>
#include <thread>

#include "gompeifield/platform/process.hpp"

namespace gompeifield::platform {
namespace {

std::wstring widen(std::string_view text) {
  if (text.empty()) {
    return {};
  }
  const int size =
      MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
  std::wstring out(static_cast<std::size_t>(size), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
  return out;
}

std::string narrow(std::wstring_view text) {
  if (text.empty()) {
    return {};
  }
  const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                       nullptr, 0, nullptr, nullptr);
  std::string out(static_cast<std::size_t>(size), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size,
                      nullptr, nullptr);
  return out;
}

std::string lastErrorText(DWORD code = GetLastError()) {
  wchar_t* buffer = nullptr;
  const DWORD len = FormatMessageW(
      FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
      nullptr, code, 0, reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
  std::string text = len ? narrow(std::wstring_view(buffer, len)) : "error " + std::to_string(code);
  if (buffer != nullptr) {
    LocalFree(buffer);
  }
  while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) {
    text.pop_back();
  }
  return text;
}

// Quotes one argument the way CommandLineToArgvW / the MSVC runtime parse it.
void appendQuoted(std::wstring& cmd, const std::wstring& arg) {
  if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
    cmd += arg;
    return;
  }
  cmd += L'"';
  for (auto it = arg.begin();; ++it) {
    std::size_t backslashes = 0;
    while (it != arg.end() && *it == L'\\') {
      ++it;
      ++backslashes;
    }
    if (it == arg.end()) {
      cmd.append(backslashes * 2, L'\\');
      break;
    }
    if (*it == L'"') {
      cmd.append(backslashes * 2 + 1, L'\\');
      cmd += L'"';
    } else {
      cmd.append(backslashes, L'\\');
      cmd += *it;
    }
  }
  cmd += L'"';
}

class Handle {
 public:
  Handle() = default;
  explicit Handle(HANDLE h) : h_(h) {}
  Handle(const Handle&) = delete;
  Handle& operator=(const Handle&) = delete;
  Handle(Handle&& other) noexcept : h_(other.release()) {}
  Handle& operator=(Handle&& other) noexcept {
    reset(other.release());
    return *this;
  }
  ~Handle() { reset(); }
  [[nodiscard]] HANDLE get() const { return h_; }
  [[nodiscard]] bool valid() const { return h_ != nullptr && h_ != INVALID_HANDLE_VALUE; }
  HANDLE release() {
    HANDLE h = h_;
    h_ = nullptr;
    return h;
  }
  void reset(HANDLE h = nullptr) {
    if (valid()) {
      CloseHandle(h_);
    }
    h_ = h;
  }

 private:
  HANDLE h_ = nullptr;
};

class WindowsChildProcess final : public ChildProcess {
 public:
  WindowsChildProcess(Handle job, Handle process, DWORD pid, Handle out, Handle err,
                      OutputHandler onOutput, ExitHandler onExit)
      : job_(std::move(job)),
        process_(std::move(process)),
        pid_(pid),
        onOutput_(std::move(onOutput)),
        onExit_(std::move(onExit)) {
    outPipe_ = std::move(out);
    errPipe_ = std::move(err);
    readers_.emplace_back([this] { readLoop(outPipe_.get(), OutputStream::kStdout); });
    readers_.emplace_back([this] { readLoop(errPipe_.get(), OutputStream::kStderr); });
    waiter_ = std::thread([this] { waitLoop(); });
  }

  WindowsChildProcess(const WindowsChildProcess&) = delete;
  WindowsChildProcess& operator=(const WindowsChildProcess&) = delete;

  ~WindowsChildProcess() override {
    kill();
    if (waiter_.joinable()) {
      waiter_.join();
    }
    // Grandchildren could keep the pipes open; the job kill above ended them,
    // but cancel any read still blocked just in case.
    for (auto& reader : readers_) {
      if (reader.joinable()) {
        CancelSynchronousIo(reader.native_handle());
        reader.join();
      }
    }
  }

  [[nodiscard]] long pid() const override { return static_cast<long>(pid_); }

  [[nodiscard]] bool running() const override { return !exited_; }

  void kill() override {
    const std::lock_guard<std::mutex> lock(killMutex_);
    if (job_.valid()) {
      TerminateJobObject(job_.get(), 137);
    }
  }

 private:
  void waitLoop() {
    WaitForSingleObject(process_.get(), INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(process_.get(), &code);
    exited_ = true;
    if (onExit_) {
      onExit_(static_cast<int>(code));
    }
  }

  void readLoop(HANDLE pipe, OutputStream stream) {
    std::string pending;
    char buffer[4096];
    while (true) {
      DWORD n = 0;
      if (!ReadFile(pipe, buffer, sizeof(buffer), &n, nullptr) || n == 0) {
        break;  // broken pipe (everyone closed it) or cancelled
      }
      pending.append(buffer, n);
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
  }

  Handle job_;
  Handle process_;
  DWORD pid_;
  Handle outPipe_;
  Handle errPipe_;
  OutputHandler onOutput_;
  ExitHandler onExit_;
  std::atomic<bool> exited_{false};
  std::mutex killMutex_;
  std::vector<std::thread> readers_;
  std::thread waiter_;
};

}  // namespace

std::unique_ptr<ChildProcess> ChildProcess::spawn(const ProcessSpec& spec, OutputHandler onOutput,
                                                  ExitHandler onExit, std::string* error) {
  const auto fail = [&](const std::string& message) -> std::unique_ptr<ChildProcess> {
    if (error != nullptr) {
      *error = message;
    }
    return nullptr;
  };

  // Job that kills everything in it when its last handle closes.
  Handle job(CreateJobObjectW(nullptr, nullptr));
  if (!job.valid()) {
    return fail("CreateJobObject failed: " + lastErrorText());
  }
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  if (!SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits,
                               sizeof(limits))) {
    return fail("SetInformationJobObject failed: " + lastErrorText());
  }

  // Pipes: the child's ends are inheritable, ours aren't.
  SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
  HANDLE outRead = nullptr;
  HANDLE outWrite = nullptr;
  HANDLE errRead = nullptr;
  HANDLE errWrite = nullptr;
  if (!CreatePipe(&outRead, &outWrite, &inherit, 0)) {
    return fail("CreatePipe failed: " + lastErrorText());
  }
  Handle outReadH(outRead);
  Handle outWriteH(outWrite);
  if (!CreatePipe(&errRead, &errWrite, &inherit, 0)) {
    return fail("CreatePipe failed: " + lastErrorText());
  }
  Handle errReadH(errRead);
  Handle errWriteH(errWrite);
  SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
  SetHandleInformation(errRead, HANDLE_FLAG_INHERIT, 0);
  Handle nulIn(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
                           OPEN_EXISTING, 0, nullptr));
  if (!nulIn.valid()) {
    return fail("can't open NUL: " + lastErrorText());
  }

  HANDLE inheritList[] = {nulIn.get(), outWrite, errWrite};
  SIZE_T attrSize = 0;
  InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
  std::vector<unsigned char> attrStorage(attrSize);
  auto* attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrStorage.data());
  if (!InitializeProcThreadAttributeList(attrs, 1, 0, &attrSize)) {
    return fail("InitializeProcThreadAttributeList failed: " + lastErrorText());
  }
  struct AttrGuard {
    LPPROC_THREAD_ATTRIBUTE_LIST list;
    ~AttrGuard() { DeleteProcThreadAttributeList(list); }
  } attrGuard{attrs};
  if (!UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inheritList,
                                 sizeof(inheritList), nullptr, nullptr)) {
    return fail("UpdateProcThreadAttribute failed: " + lastErrorText());
  }

  STARTUPINFOEXW startup{};
  startup.StartupInfo.cb = sizeof(startup);
  startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  startup.StartupInfo.hStdInput = nulIn.get();
  startup.StartupInfo.hStdOutput = outWrite;
  startup.StartupInfo.hStdError = errWrite;
  startup.lpAttributeList = attrs;

  const std::wstring exe = spec.executable.wstring();
  std::wstring cmd;
  appendQuoted(cmd, exe);
  for (const auto& arg : spec.args) {
    cmd += L' ';
    appendQuoted(cmd, widen(arg));
  }

  // Environment block: "K=V\0K=V\0\0", sorted (case-insensitive) as Windows expects.
  std::vector<std::pair<std::wstring, std::wstring>> vars;
  for (const auto& [key, value] : spec.environment) {
    vars.emplace_back(widen(key), widen(value));
  }
  std::sort(vars.begin(), vars.end(), [](const auto& a, const auto& b) {
    return _wcsicmp(a.first.c_str(), b.first.c_str()) < 0;
  });
  std::wstring envBlock;
  for (const auto& [key, value] : vars) {
    envBlock += key + L"=" + value;
    envBlock.push_back(L'\0');
  }
  envBlock.push_back(L'\0');

  const std::wstring cwd = spec.workingDirectory.wstring();
  PROCESS_INFORMATION info{};
  const BOOL created = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                                      CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT |
                                          CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
                                      envBlock.data(), cwd.empty() ? nullptr : cwd.c_str(),
                                      &startup.StartupInfo, &info);
  if (!created) {
    return fail("can't start " + spec.executable.string() + ": " + lastErrorText());
  }
  Handle process(info.hProcess);
  Handle thread(info.hThread);

  // Into the job before it runs any code, so nothing it starts escapes.
  if (!AssignProcessToJobObject(job.get(), process.get())) {
    const std::string why = lastErrorText();
    TerminateProcess(process.get(), 1);
    return fail("AssignProcessToJobObject failed: " + why);
  }
  ResumeThread(thread.get());

  // Close our copies of the child's pipe ends so reads end when the child exits.
  outWriteH.reset();
  errWriteH.reset();

  return std::make_unique<WindowsChildProcess>(std::move(job), std::move(process), info.dwProcessId,
                                               std::move(outReadH), std::move(errReadH),
                                               std::move(onOutput), std::move(onExit));
}

std::map<std::string, std::string> baseEnvironment() {
  static constexpr const wchar_t* kPassThrough[] = {L"PATH",
                                                    L"PATHEXT",
                                                    L"SystemRoot",
                                                    L"SystemDrive",
                                                    L"windir",
                                                    L"ComSpec",
                                                    L"TEMP",
                                                    L"TMP",
                                                    L"USERPROFILE",
                                                    L"APPDATA",
                                                    L"LOCALAPPDATA",
                                                    L"ProgramData",
                                                    L"ProgramFiles",
                                                    L"OS",
                                                    L"NUMBER_OF_PROCESSORS",
                                                    L"PROCESSOR_ARCHITECTURE"};
  std::map<std::string, std::string> env;
  for (const wchar_t* key : kPassThrough) {
    const DWORD size = GetEnvironmentVariableW(key, nullptr, 0);
    if (size == 0) {
      continue;
    }
    std::wstring value(size, L'\0');
    const DWORD written = GetEnvironmentVariableW(key, value.data(), size);
    value.resize(written);
    env[narrow(key)] = narrow(value);
  }
  return env;
}

bool processExists(long pid) {
  if (pid <= 0) {
    return false;
  }
  Handle process(OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid)));
  if (!process.valid()) {
    return GetLastError() == ERROR_ACCESS_DENIED;
  }
  return WaitForSingleObject(process.get(), 0) == WAIT_TIMEOUT;
}

long currentProcessId() { return static_cast<long>(GetCurrentProcessId()); }

std::string_view platformName() { return "windows-x86_64"; }

std::string executableName(std::string_view base) { return std::string(base) + ".exe"; }

}  // namespace gompeifield::platform
