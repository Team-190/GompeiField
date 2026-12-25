#include "gompeifield/platform/process.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace gompeifield::platform {
namespace {

using namespace std::chrono_literals;

// Collects output and the exit code from a ChildProcess's handlers.
struct Collector {
  std::mutex mutex;
  std::condition_variable cv;
  std::vector<std::string> out;
  std::vector<std::string> err;
  std::optional<int> exitCode;

  ChildProcess::OutputHandler outputHandler() {
    return [this](OutputStream stream, std::string line) {
      const std::lock_guard<std::mutex> lock(mutex);
      (stream == OutputStream::kStdout ? out : err).push_back(std::move(line));
      cv.notify_all();
    };
  }
  ChildProcess::ExitHandler exitHandler() {
    return [this](int code) {
      const std::lock_guard<std::mutex> lock(mutex);
      exitCode = code;
      cv.notify_all();
    };
  }
  std::optional<int> waitForExit(std::chrono::milliseconds timeout = 10s) {
    std::unique_lock<std::mutex> lock(mutex);
    cv.wait_for(lock, timeout, [this] { return exitCode.has_value(); });
    return exitCode;
  }
  bool waitForOutput(std::size_t lines, std::chrono::milliseconds timeout = 10s) {
    std::unique_lock<std::mutex> lock(mutex);
    return cv.wait_for(lock, timeout, [&] { return out.size() >= lines; });
  }
};

ProcessSpec helper(std::vector<std::string> args) {
  ProcessSpec spec;
  spec.executable = GF_PROCESS_HELPER;
  spec.args = std::move(args);
  spec.environment = baseEnvironment();
  return spec;
}

bool waitUntil(const std::function<bool()>& condition, std::chrono::milliseconds timeout = 10s) {
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (std::chrono::steady_clock::now() < deadline) {
    if (condition()) {
      return true;
    }
    std::this_thread::sleep_for(20ms);
  }
  return condition();
}

TEST(ChildProcess, CapturesStdoutAndStderrLines) {
  Collector c;
  std::string error;
  auto child = ChildProcess::spawn(helper({"echo", "hello field"}), c.outputHandler(),
                                   c.exitHandler(), &error);
  ASSERT_NE(child, nullptr) << error;
  EXPECT_EQ(c.waitForExit(), 0);
  ASSERT_TRUE(c.waitForOutput(1));
  child.reset();  // joins the readers, so all output has arrived
  EXPECT_EQ(c.out, std::vector<std::string>{"hello field"});
  EXPECT_EQ(c.err, std::vector<std::string>{"err:hello field"});
}

TEST(ChildProcess, ReportsExitCode) {
  for (const int code : {0, 3, 78}) {
    Collector c;
    auto child = ChildProcess::spawn(helper({"exit", std::to_string(code)}), c.outputHandler(),
                                     c.exitHandler(), nullptr);
    ASSERT_NE(child, nullptr);
    EXPECT_EQ(c.waitForExit(), code);
    EXPECT_FALSE(child->running());
  }
}

TEST(ChildProcess, PassesOnlyTheGivenEnvironment) {
  auto spec = helper({"env", "GOMPEIFIELD_TOOL_ID"});
  spec.environment["GOMPEIFIELD_TOOL_ID"] = "hello-field";
  Collector c;
  auto child = ChildProcess::spawn(spec, c.outputHandler(), c.exitHandler(), nullptr);
  ASSERT_NE(child, nullptr);
  EXPECT_EQ(c.waitForExit(), 0);
  child.reset();
  EXPECT_EQ(c.out, std::vector<std::string>{"hello-field"});

  Collector c2;
  auto child2 = ChildProcess::spawn(helper({"env", "GF_SHOULD_NOT_LEAK"}), c2.outputHandler(),
                                    c2.exitHandler(), nullptr);
  ASSERT_NE(child2, nullptr);
  EXPECT_EQ(c2.waitForExit(), 0);
  child2.reset();
  EXPECT_EQ(c2.out, std::vector<std::string>{"<unset>"});
}

TEST(ChildProcess, UsesWorkingDirectory) {
  const auto dir = std::filesystem::temp_directory_path() /
                   ("gf-proc-cwd-" + std::to_string(currentProcessId()));
  std::filesystem::create_directories(dir);
  auto spec = helper({"cwd"});
  spec.workingDirectory = dir;
  Collector c;
  auto child = ChildProcess::spawn(spec, c.outputHandler(), c.exitHandler(), nullptr);
  ASSERT_NE(child, nullptr);
  EXPECT_EQ(c.waitForExit(), 0);
  child.reset();
  ASSERT_EQ(c.out.size(), 1U);
  EXPECT_TRUE(std::filesystem::equivalent(c.out[0], dir)) << c.out[0];
  std::filesystem::remove_all(dir);
}

TEST(ChildProcess, FailsCleanlyForMissingExecutable) {
  ProcessSpec spec;
  spec.executable =
      std::filesystem::temp_directory_path() / "gf-definitely-not-here" / executableName("tool");
  std::string error;
  auto child = ChildProcess::spawn(spec, nullptr, nullptr, &error);
  EXPECT_EQ(child, nullptr);
  EXPECT_NE(error.find("gf-definitely-not-here"), std::string::npos) << error;
}

TEST(ChildProcess, KillEndsProcessAndGrandchildren) {
  const auto pidFile = std::filesystem::temp_directory_path() /
                       ("gf-grandchild-" + std::to_string(currentProcessId()) + ".pid");
  std::filesystem::remove(pidFile);
  Collector c;
  auto child = ChildProcess::spawn(helper({"grandchild", pidFile.string()}), c.outputHandler(),
                                   c.exitHandler(), nullptr);
  ASSERT_NE(child, nullptr);
  ASSERT_TRUE(waitUntil([&] { return std::filesystem::exists(pidFile); }));
  long grandchild = 0;
  std::ifstream(pidFile) >> grandchild;
  ASSERT_GT(grandchild, 0);
  EXPECT_TRUE(processExists(grandchild));
  EXPECT_TRUE(child->running());

  const long pid = child->pid();
  child->kill();
  EXPECT_TRUE(c.waitForExit().has_value());
  EXPECT_FALSE(child->running());
  // The grandchild is reparented to init and reaped there; give it a moment.
  EXPECT_TRUE(waitUntil([&] { return !processExists(grandchild); })) << "grandchild " << grandchild;
  child.reset();
  EXPECT_FALSE(processExists(pid));
  std::filesystem::remove(pidFile);
}

TEST(ChildProcess, DestructorKillsRunningProcess) {
  Collector c;
  auto child = ChildProcess::spawn(helper({"sleep"}), c.outputHandler(), c.exitHandler(), nullptr);
  ASSERT_NE(child, nullptr);
  const long pid = child->pid();
  EXPECT_TRUE(processExists(pid));
  child.reset();
  EXPECT_TRUE(c.exitCode.has_value());
  EXPECT_FALSE(processExists(pid));
}

TEST(Platform, Names) {
#ifdef _WIN32
  EXPECT_EQ(platformName(), "windows-x86_64");
  EXPECT_EQ(executableName("bin/tool"), "bin/tool.exe");
#else
  EXPECT_EQ(platformName(), "linux-x86_64");
  EXPECT_EQ(executableName("bin/tool"), "bin/tool");
#endif
  EXPECT_TRUE(processExists(currentProcessId()));
  EXPECT_FALSE(baseEnvironment().empty());
}

}  // namespace
}  // namespace gompeifield::platform
