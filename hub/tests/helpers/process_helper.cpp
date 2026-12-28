// Child process used by the platform process tests. Modes:
//   echo <text>             print <text> to stdout and "err:<text>" to stderr, exit 0
//   exit <code>             exit with <code>
//   sleep                   sleep until killed
//   env <NAME>              print the value of NAME (or "<unset>")
//   cwd                     print the working directory
//   escape                  start a grandchild that kill() can't reach and that
//                           keeps our stdout open (Unix); print its pid; exit 0
//   grandchild <pid-file>   start a sleeping grandchild, write its pid to <pid-file>, sleep

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace {

[[noreturn]] void sleepForever() {
  while (true) {
    std::this_thread::sleep_for(std::chrono::seconds(1));
  }
}

long startGrandchild(const char* self) {
#ifdef _WIN32
  std::wstring cmd = L"\"";
  const std::string selfStr(self);
  cmd += std::wstring(selfStr.begin(), selfStr.end());
  cmd += L"\" sleep";
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION info{};
  if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                      nullptr, &startup, &info)) {
    return -1;
  }
  CloseHandle(info.hThread);
  CloseHandle(info.hProcess);
  return static_cast<long>(info.dwProcessId);
#else
  const pid_t pid = ::fork();
  if (pid == 0) {
    ::execl(self, self, "sleep", static_cast<char*>(nullptr));
    ::_exit(127);
  }
  return static_cast<long>(pid);
#endif
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::cerr << "usage: process_helper <mode> [arg]\n";
    return 2;
  }
  const std::string mode = argv[1];
  const std::string arg = argc > 2 ? argv[2] : "";
  if (mode == "echo") {
    std::cout << arg << std::endl;
    std::cerr << "err:" << arg << std::endl;
    return 0;
  }
  if (mode == "raw") {  // the argument as it is, with no newline after it
#ifdef _WIN32
    ::_setmode(::_fileno(stdout), _O_BINARY);  // or every \n is written as \r\n
#endif
    std::cout << arg << std::flush;
    return 0;
  }
  if (mode == "exit") {
    return std::atoi(arg.c_str());
  }
  if (mode == "sleep") {
    sleepForever();
  }
  if (mode == "env") {
    const char* value = std::getenv(arg.c_str());
    std::cout << (value != nullptr ? value : "<unset>") << std::endl;
    return 0;
  }
  if (mode == "cwd") {
    std::cout << std::filesystem::current_path().string() << std::endl;
    return 0;
  }
#ifndef _WIN32
  if (mode == "escape") {
    if (::fork() == 0) {
      ::setsid();
      std::cout << ::getpid() << std::endl;
      ::sleep(20);  // the test ends it sooner
    }
    return 0;
  }
#endif
  if (mode == "grandchild") {
    const long pid = startGrandchild(argv[0]);
    {
      std::ofstream out(arg + ".tmp");
      out << pid;
    }
    std::filesystem::rename(arg + ".tmp", arg);
    std::cout << "started " << pid << std::endl;
    sleepForever();
  }
  std::cerr << "unknown mode " << mode << "\n";
  return 2;
}
