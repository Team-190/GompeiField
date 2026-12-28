#include "gompeifield/hub/bundle.hpp"

#include <gtest/gtest.h>
#include <miniz.h>

#include <map>

#include "faults.hpp"
#include "gompeifield/hub/bundle_store.hpp"
#include "gompeifield/util/files.hpp"
#include "temp_dir.hpp"

namespace gompeifield::hub {
namespace {

namespace fs = std::filesystem;
using gompeifield::testing::TempDir;

const manifest::ManifestLoader& loader() {
  static const manifest::ManifestLoader instance;
  return instance;
}

std::string manifestText(std::string_view id = "demo", std::string_view version = "1.0.0") {
  return "[tool]\nid = \"" + std::string(id) + "\"\nname = \"Demo\"\nversion = \"" +
         std::string(version) +
         "\"\nsdk_version = \"1\"\n"
         "[run]\nplatforms = [\"linux-x86_64\", \"windows-x86_64\"]\n"
         "entrypoint.linux-x86_64 = \"bin/demo\"\nentrypoint.windows-x86_64 = \"bin/demo.exe\"\n"
         "[config]\nschema = \"config.schema.json\"\ndefault = \"config.default.json\"\n";
}

using Files = std::map<std::string, std::string>;

Files toolFiles(std::string_view id = "demo", std::string_view version = "1.0.0") {
  return {{"gompeifield-tool.toml", manifestText(id, version)},
          {"config.schema.json", R"({"type":"object"})"},
          {"config.default.json", "{}"},
          {"bin/demo", "#!/bin/sh\n"},
          {"bin/demo.exe", "MZ"}};
}

// A zip with exactly these entries; mode (Unix) per entry when given.
std::string zip(const Files& files, const std::map<std::string, std::uint32_t>& modes = {}) {
  mz_zip_archive archive{};
  EXPECT_TRUE(mz_zip_writer_init_heap(&archive, 0, 0));
  // miniz won't write some of the names the tests need ("/abs", "a\\b"), so
  // those go in under a placeholder of the same length, patched afterwards.
  std::vector<std::pair<std::string, std::string>> patches;
  for (const auto& [name, contents] : files) {
    if (!mz_zip_writer_add_mem(&archive, name.c_str(), contents.data(), contents.size(),
                               static_cast<mz_uint>(MZ_DEFAULT_LEVEL))) {
      const std::string placeholder(name.size(), 'Q');
      EXPECT_TRUE(mz_zip_writer_add_mem(&archive, placeholder.c_str(), contents.data(),
                                        contents.size(), static_cast<mz_uint>(MZ_DEFAULT_LEVEL)))
          << name;
      patches.emplace_back(placeholder, name);
    }
  }
  void* data = nullptr;
  size_t size = 0;
  EXPECT_TRUE(mz_zip_writer_finalize_heap_archive(&archive, &data, &size));
  std::string out(static_cast<const char*>(data), size);
  mz_zip_writer_end(&archive);
  mz_free(data);
  for (const auto& [placeholder, name] : patches) {
    for (auto at = out.find(placeholder); at != std::string::npos; at = out.find(placeholder, at)) {
      out.replace(at, name.size(), name);
    }
  }
  // Set "made by Unix" and a mode in the central directory, where miniz's
  // writer has no option for it.
  for (const auto& [name, mode] : modes) {
    const std::string signature("PK\x01\x02", 4);
    for (auto at = out.find(signature); at != std::string::npos; at = out.find(signature, at + 4)) {
      const std::size_t nameLength = static_cast<unsigned char>(out[at + 28]) |
                                     (std::size_t{static_cast<unsigned char>(out[at + 29])} << 8);
      if (out.compare(at + 46, nameLength, name) != 0) {
        continue;
      }
      out[at + 5] = 3;  // version made by: Unix
      const std::uint32_t attr = mode << 16;
      for (std::size_t i = 0; i < 4; ++i) {
        out[at + 38 + i] = static_cast<char>((attr >> (8 * i)) & 0xffU);
      }
    }
  }
  return out;
}

// Overwrites a 16-bit field of an entry's record in the central directory.
std::string patched(std::string archive, std::string_view name, std::size_t offset,
                    std::uint16_t value) {
  const std::string signature("PK\x01\x02", 4);
  for (auto at = archive.find(signature); at != std::string::npos;
       at = archive.find(signature, at + 4)) {
    if (archive.compare(at + 46, name.size(), name) == 0) {
      archive[at + offset] = static_cast<char>(value & 0xffU);
      archive[at + offset + 1] = static_cast<char>(value >> 8U);
      return archive;
    }
  }
  ADD_FAILURE() << "no entry " << name;
  return archive;
}
constexpr std::size_t kFlags = 8;  // offsets in a central directory record
constexpr std::size_t kMethod = 10;
constexpr std::size_t kCrc = 16;
constexpr std::size_t kSize = 24;

std::vector<std::string> messages(const std::vector<bundle::Issue>& issues) {
  std::vector<std::string> out;
  for (const auto& issue : issues) {
    out.push_back(issue.path + ": " + issue.message);
  }
  return out;
}

bool mentions(const std::vector<bundle::Issue>& issues, std::string_view text) {
  for (const auto& m : messages(issues)) {
    if (m.find(text) != std::string::npos) {
      return true;
    }
  }
  return false;
}

TEST(Bundle, EntryNamesMustBePortableAndRelative) {
  EXPECT_FALSE(bundle::checkEntryName("bin/tool"));
  EXPECT_FALSE(bundle::checkEntryName("assets/"));
  EXPECT_FALSE(bundle::checkEntryName("lib/pkg/__init__.py"));
  for (const char* bad :
       {"",     "/etc/passwd", "../escape", "a/../../b", "a//b",      "./a",    "a\\b",
        "C:/x", "con.txt",     "lib/NUL",   "trailing.", "space ",    "a?b",    "a*b",
        "a\"b", "a<b",         "a>b",       "a|b",       "tab\there", "del\x7f"}) {
    EXPECT_TRUE(bundle::checkEntryName(bad)) << bad;
  }
  EXPECT_FALSE(bundle::checkEntryName(std::string(255, 'a')));
  EXPECT_TRUE(bundle::checkEntryName(std::string(256, 'a')));
  std::string deep;
  for (int i = 0; i < 600; ++i) {
    deep += "a/";
  }
  EXPECT_TRUE(bundle::checkEntryName(deep + "b"));
}

TEST(Bundle, ExtractsAToolAndMakesBinExecutable) {
  TempDir tmp;
  const fs::path dest = tmp.path() / "out";
  EXPECT_TRUE(bundle::extract(zip(toolFiles()), dest).empty());
  EXPECT_EQ(util::readFile(dest / "gompeifield-tool.toml"), manifestText());
  EXPECT_EQ(util::readFile(dest / "bin" / "demo"), "#!/bin/sh\n");
#ifndef _WIN32
  EXPECT_NE(fs::status(dest / "bin" / "demo").permissions() & fs::perms::owner_exec,
            fs::perms::none);
  EXPECT_EQ(fs::status(dest / "config.schema.json").permissions() & fs::perms::owner_exec,
            fs::perms::none);
#endif
}

TEST(Bundle, KeepsTheExecuteBitFromAUnixZip) {
  TempDir tmp;
  auto files = toolFiles();
  files["tools/helper"] = "x";
  EXPECT_TRUE(bundle::extract(zip(files, {{"tools/helper", 0100755}}), tmp.path() / "out").empty());
#ifndef _WIN32
  EXPECT_NE(
      fs::status(tmp.path() / "out" / "tools" / "helper").permissions() & fs::perms::owner_exec,
      fs::perms::none);
#endif
}

TEST(Bundle, RefusesUnsafeArchivesAndLeavesNothingBehind) {
  TempDir tmp;
  const fs::path dest = tmp.path() / "out";
  const auto refused = [&](const std::string& archive, std::string_view why,
                           const bundle::Limits& limits = {}) {
    const auto issues = bundle::extract(archive, dest, limits);
    EXPECT_TRUE(mentions(issues, why))
        << why << " not in: " << ::testing::PrintToString(messages(issues));
    EXPECT_FALSE(fs::exists(dest));
  };
  auto files = toolFiles();

  refused("not a zip at all", "not a zip archive");
  refused(zip({{"../escape", "x"}}), "'.' or '..'");
  refused(zip({{"/abs", "x"}}), "absolute path");
  refused(zip({{"a\\b", "x"}}), "backslash");
  refused(zip({{"Readme", "x"}, {"README", "y"}}), "differing only in case");
  refused(zip({{"bin", "x"}, {"bin/tool", "y"}}), "is a file, not a folder");
  refused(zip({{"link", "/etc/passwd"}}, {{"link", 0120777}}), "symbolic links");
  refused(zip(files), "at most 2 are allowed", bundle::Limits{.maxEntries = 2});
  refused(zip({{"big", std::string(5000, 'a')}}), "larger than 1000 bytes",
          bundle::Limits{.maxFileBytes = 1000});
  refused(zip({{"a", std::string(600, 'a')}, {"b", std::string(600, 'b')}}),
          "unpacks to 1200 bytes", bundle::Limits{.maxTotalBytes = 1000});

  const auto one = zip({{"a", std::string(100, 'a')}});
  refused(patched(one, "a", kFlags, 1), "encrypted entries");
  refused(patched(one, "a", kMethod, 99), "a zip feature this hub can't read");
  refused(patched(one, "a", kCrc, 0x1234), "can't unpack");
  // Says it's 10 bytes, and unpacks to 100.
  refused(patched(one, "a", kSize, 10), "can't unpack");

  fs::create_directories(dest);
  EXPECT_TRUE(mentions(bundle::extract(zip(files), dest), "already exists"));
}

TEST(Bundle, UnpacksFolderEntries) {
  TempDir tmp;
  const fs::path dest = tmp.path() / "out";
  EXPECT_TRUE(bundle::extract(zip({{"assets/", ""}, {"assets/logo", "x"}}), dest).empty());
  EXPECT_TRUE(fs::is_directory(dest / "assets"));
  EXPECT_EQ(util::readFile(dest / "assets" / "logo"), "x");

  // The same folder twice does no harm.
  EXPECT_TRUE(bundle::extract(zip({{"a/", ""}, {"A/", ""}}), tmp.path() / "twice").empty());
}

TEST(Bundle, SaysWhyItCantUnpack) {
  TempDir tmp;
  tmp.write("a-file", "x");
  EXPECT_TRUE(
      mentions(bundle::extract(zip({{"a", "x"}}), tmp.path() / "a-file" / "out"), "can't create"));
#ifndef _WIN32
  {
    const gompeifield::testing::FullDisk full;
    EXPECT_TRUE(mentions(bundle::extract(zip({{"a", "x"}}), tmp.path() / "out"), "can't write"));
    const std::string big(1U << 20U, 'x');  // more than is held in memory before writing
    EXPECT_FALSE(bundle::extract(zip({{"a", big}}), tmp.path() / "out").empty());
  }
  EXPECT_FALSE(fs::exists(tmp.path() / "out"));

  // Names that are fine in the bundle, but not where it's unpacked.
  const auto deep = gompeifield::testing::deepFolder(tmp.path()) / "out";
  const std::string longName(250, 'n');
  EXPECT_TRUE(mentions(bundle::extract(zip({{longName + "/", ""}}), deep), "can't create folder"));
  EXPECT_TRUE(mentions(bundle::extract(zip({{longName, "x"}}), deep), "can't write"));
#endif
}

TEST(Bundle, ChecksTheToolInsideTheBundle) {
  TempDir tmp;
  const auto check = [&](Files files, std::optional<std::string_view> platform = "linux-x86_64") {
    static int n = 0;
    const fs::path dir = tmp.path() / std::to_string(n++);
    EXPECT_TRUE(bundle::extract(zip(files), dir).empty());
    return bundle::checkToolDir(dir, loader(), platform);
  };

  const auto good = check(toolFiles());
  ASSERT_TRUE(good.tool) << ::testing::PrintToString(messages(good.issues));
  EXPECT_EQ(good.tool->manifest.id, "demo");

  auto noManifest = toolFiles();
  noManifest.erase("gompeifield-tool.toml");
  EXPECT_TRUE(mentions(check(noManifest).issues, "has its manifest at the top"));

  auto missingWindows = toolFiles();
  missingWindows.erase("bin/demo.exe");
  EXPECT_TRUE(
      mentions(check(missingWindows).issues, "entrypoint for windows-x86_64 isn't in the bundle"));

  auto badManifest = toolFiles();
  badManifest["gompeifield-tool.toml"] = "[tool]\nid = \"Not A Slug\"\n";
  EXPECT_FALSE(check(badManifest).tool);

  auto linuxOnly = toolFiles();
  linuxOnly["gompeifield-tool.toml"] =
      "[tool]\nid = \"demo\"\nname = \"Demo\"\nversion = \"1.0.0\"\nsdk_version = \"1\"\n"
      "[run]\nplatforms = [\"linux-x86_64\"]\nentrypoint.linux-x86_64 = \"bin/demo\"\n"
      "[config]\nschema = \"config.schema.json\"\ndefault = \"config.default.json\"\n";
  EXPECT_TRUE(mentions(check(linuxOnly, "windows-x86_64").issues,
                       "runs on linux-x86_64, not windows-x86_64"));

  EXPECT_TRUE(mentions(check(toolFiles(), "linux-aarch64").issues,
                       "runs on linux-x86_64, windows-x86_64, not linux-aarch64"));

  auto badDefault = toolFiles();
  badDefault["config.schema.json"] = R"({"type":"object","required":["rate"]})";
  EXPECT_TRUE(mentions(check(badDefault).issues, "doesn't pass config.schema"));
}

TEST(Bundle, PacksAFolderThatUnpacksTheSame) {
  TempDir tmp;
  for (const auto& [name, contents] : toolFiles()) {
    tmp.write(fs::path("src") / name, contents);
  }
  tmp.write("src/.git/config", "left out");
  tmp.write("src/.gitignore", "left out");
  const fs::path out = tmp.path() / "demo-1.0.0.gftool";
  ASSERT_FALSE(bundle::pack(tmp.path() / "src", out));
  const auto archive = util::readFile(out);
  ASSERT_TRUE(archive);
  ASSERT_TRUE(bundle::extract(*archive, tmp.path() / "back").empty());
  for (const auto& [name, contents] : toolFiles()) {
    EXPECT_EQ(util::readFile(tmp.path() / "back" / name), contents) << name;
  }
  EXPECT_FALSE(fs::exists(tmp.path() / "back" / ".git"));
  EXPECT_FALSE(fs::exists(tmp.path() / "back" / ".gitignore"));
  EXPECT_TRUE(bundle::checkToolDir(tmp.path() / "back", loader(), std::nullopt).tool);
  // Packing the same files again gives the same bytes.
  const fs::path again = tmp.path() / "again.gftool";
  ASSERT_FALSE(bundle::pack(tmp.path() / "src", again));
  EXPECT_EQ(util::readFile(again), archive);
  EXPECT_EQ(bundle::fileName(
                bundle::checkToolDir(tmp.path() / "back", loader(), std::nullopt).tool->manifest),
            "demo-1.0.0.gftool");
}

TEST(Bundle, SaysWhyItCantPack) {
  TempDir tmp;
  const fs::path out = tmp.path() / "out.gftool";
  const auto refused = [&](const fs::path& dir, std::string_view why) {
    const auto error = bundle::pack(dir, out);
    ASSERT_TRUE(error) << why;
    EXPECT_NE(error->find(why), std::string::npos) << *error;
    EXPECT_FALSE(fs::exists(out));
  };
  tmp.write("a-file", "x");
  refused(tmp.path() / "a-file", "isn't a folder");
  tmp.write("ok/a", "x");
  EXPECT_NE(bundle::pack(tmp.path() / "ok", tmp.path() / "a-file" / "out.gftool")
                .value_or("")
                .find("can't write"),
            std::string::npos);
#ifndef _WIN32
  tmp.write("bad-name/what?", "x");
  refused(tmp.path() / "bad-name", "what?: ");
  tmp.write("link/a", "x");
  fs::create_symlink("a", tmp.path() / "link" / "b");
  refused(tmp.path() / "link", "bundles can't hold links");
  tmp.write("secret/a", "x");
  tmp.write("closed/b/inside", "x");
  tmp.write("closed/c", "x");
  {
    const gompeifield::testing::Restricted closed(tmp.path() / "closed" / "b", 0000);
    refused(tmp.path() / "closed", "can't list " + (tmp.path() / "closed" / "b").string());
  }
  const gompeifield::testing::Restricted unreadable(tmp.path() / "secret" / "a", 0000);
  refused(tmp.path() / "secret", "can't read");
#endif
}

TEST(BundleStore, InstallsUpgradesSwapsAndRemoves) {
  TempDir tmp;
  BundleStore store(tmp.path() / "bundles");

  auto v1 = store.stage(zip(toolFiles("demo", "1.0.0")), loader(), "linux-x86_64");
  ASSERT_TRUE(v1.staged) << ::testing::PrintToString(messages(v1.issues));
  const std::string v1Folder = v1.staged->folder;
  EXPECT_TRUE(v1Folder.starts_with("1.0.0-"));
  std::string error;
  auto installed = store.commit(std::move(*v1.staged), loader(), "linux-x86_64", &error);
  ASSERT_TRUE(installed) << error;
  EXPECT_EQ(installed->dir, tmp.path() / "bundles" / "demo" / v1Folder);
  EXPECT_EQ(store.versions("demo")->current, v1Folder);
  EXPECT_FALSE(store.versions("demo")->previous);

  const auto v2Bundle = zip(toolFiles("demo", "2.0.0"));
  auto v2 = store.stage(v2Bundle, loader(), "linux-x86_64");
  ASSERT_TRUE(v2.staged);
  const std::string v2Folder = v2.staged->folder;
  ASSERT_TRUE(store.commit(std::move(*v2.staged), loader(), "linux-x86_64", &error));
  EXPECT_EQ(store.versions("demo")->current, v2Folder);
  EXPECT_EQ(store.versions("demo")->previous, v1Folder);

  // Only current and previous are kept.
  auto v3 = store.stage(zip(toolFiles("demo", "3.0.0")), loader(), "linux-x86_64");
  ASSERT_TRUE(store.commit(std::move(*v3.staged), loader(), "linux-x86_64", &error));
  EXPECT_FALSE(fs::exists(tmp.path() / "bundles" / "demo" / v1Folder));
  EXPECT_TRUE(fs::exists(tmp.path() / "bundles" / "demo" / v2Folder));

  auto back = store.swap("demo", loader(), "linux-x86_64", &error);
  ASSERT_TRUE(back) << error;
  EXPECT_EQ(back->manifest.version, "2.0.0");
  EXPECT_EQ(store.versions("demo")->previous.value_or("").substr(0, 6), "3.0.0-");

  // The current version is what a restarted hub loads.
  const auto scan = store.scan(loader(), "linux-x86_64");
  ASSERT_EQ(scan.tools.size(), 1U) << ::testing::PrintToString(scan.errors);
  EXPECT_EQ(scan.tools[0].manifest.version, "2.0.0");

  // Reinstalling the current bundle changes nothing. (Zipping the files again
  // would make another bundle: an archive has the time in it.)
  auto again = store.stage(v2Bundle, loader(), "linux-x86_64");
  ASSERT_TRUE(store.commit(std::move(*again.staged), loader(), "linux-x86_64", &error));
  EXPECT_EQ(store.versions("demo")->current, v2Folder);
  EXPECT_EQ(store.versions("demo")->previous.value_or("").substr(0, 6), "3.0.0-");

  ASSERT_TRUE(store.remove("demo", &error));
  EXPECT_FALSE(store.versions("demo"));
  EXPECT_TRUE(store.scan(loader(), "linux-x86_64").tools.empty());
}

TEST(BundleStore, RefusedBundlesAndStagingLeaveNothingBehind) {
  TempDir tmp;
  BundleStore store(tmp.path() / "bundles");
  auto files = toolFiles();
  files.erase("bin/demo");
  EXPECT_FALSE(store.stage(zip(files), loader(), "linux-x86_64").staged);
  std::string error;
  EXPECT_FALSE(store.swap("demo", loader(), "linux-x86_64", &error));
  EXPECT_NE(error.find("no previous version"), std::string::npos);

  auto staged = store.stage(zip(toolFiles()), loader(), "linux-x86_64");
  ASSERT_TRUE(staged.staged);
  // A hub restart clears what was being installed.
  EXPECT_TRUE(store.scan(loader(), "linux-x86_64").tools.empty());
  EXPECT_FALSE(fs::exists(staged.staged->dir));
  EXPECT_TRUE(fs::is_empty(tmp.path() / "bundles"));
}

class BrokenBundleStore : public ::testing::Test {
 protected:
  // Installs the demo tool, and returns the folder it's in.
  std::string install(std::string_view version) {
    auto staged = store.stage(zip(toolFiles("demo", version)), loader(), "linux-x86_64");
    EXPECT_TRUE(staged.staged);
    const std::string folder = staged.staged->folder;
    EXPECT_TRUE(store.commit(std::move(*staged.staged), loader(), "linux-x86_64", &error)) << error;
    return folder;
  }
  // Tries to, and returns the error.
  std::string commitError(std::string_view platform = "linux-x86_64") {
    auto staged = store.stage(zip(toolFiles()), loader(), "linux-x86_64");
    EXPECT_TRUE(staged.staged);
    EXPECT_FALSE(store.commit(std::move(*staged.staged), loader(), platform, &error));
    EXPECT_TRUE(fs::is_empty(root() / ".staging"));
    return error;
  }
  [[nodiscard]] fs::path root() const { return tmp.path() / "bundles"; }

  TempDir tmp;
  BundleStore store{tmp.path() / "bundles"};
  std::string error;
};

TEST_F(BrokenBundleStore, RefusesAVersionThatCantBeAFolderName) {
  const auto result = store.stage(zip(toolFiles("demo", "1.0.0-" + std::string(300, 'a'))),
                                  loader(), "linux-x86_64");
  EXPECT_FALSE(result.staged);
  EXPECT_TRUE(mentions(result.issues, "can't be used as a folder name"));
}

TEST_F(BrokenBundleStore, RefusesAVersionWithASlash) {
  // The manifest schema doesn't allow one; this is in case it ever does.
  const manifest::ManifestLoader permissive(R"({"type": "object"})");
  const auto result = store.stage(zip(toolFiles("demo", "1/0")), permissive, "linux-x86_64");
  EXPECT_FALSE(result.staged);
  EXPECT_TRUE(mentions(result.issues, "has a '/'"));
}

TEST_F(BrokenBundleStore, SayingWhyIsOptional) {
  EXPECT_FALSE(store.swap("demo", loader(), "linux-x86_64", nullptr));
  const auto v1 = install("1.0.0");
  EXPECT_FALSE(store.swap("demo", loader(), "linux-x86_64", nullptr));  // the only version
  install("2.0.0");
  fs::remove_all(root() / "demo" / v1);
  EXPECT_FALSE(store.swap("demo", loader(), "linux-x86_64", nullptr));
  const auto commit = [&](std::string_view platform) {
    auto staged = store.stage(zip(toolFiles("other")), loader(), "linux-x86_64");
    ASSERT_TRUE(staged.staged);
    EXPECT_FALSE(store.commit(std::move(*staged.staged), loader(), platform, nullptr));
  };
  commit("linux-aarch64");
  fs::create_directories(root() / "other" / "state.json" / "in-the-way");
  commit("linux-x86_64");
  fs::remove_all(root() / "other");
  tmp.write("bundles/other", "a file where the tool's folder goes");
  commit("linux-x86_64");
  EXPECT_FALSE(bundle::readArchive(tmp.path() / "missing.gftool", nullptr));
}

TEST_F(BrokenBundleStore, ClearsOldFoldersOnTheFirstInstall) {
  tmp.write("bundles/demo/left-over/file", "x");
  install("1.0.0");
  EXPECT_FALSE(fs::exists(root() / "demo" / "left-over"));
}

TEST_F(BrokenBundleStore, SaysWhyItCantInstall) {
  tmp.write("bundles/demo", "a file where the tool's folder goes");
  EXPECT_NE(commitError().find("can't move the bundle into"), std::string::npos) << error;
  fs::remove(root() / "demo");

  EXPECT_NE(commitError("linux-aarch64").find("doesn't support linux-aarch64"), std::string::npos)
      << error;

  fs::create_directories(root() / "demo" / "state.json" / "in-the-way");
  EXPECT_NE(commitError().find("can't save"), std::string::npos) << error;
}

TEST_F(BrokenBundleStore, SaysWhyItCantSwap) {
  const auto v1 = install("1.0.0");
  const auto v2 = install("2.0.0");
#ifndef _WIN32
  {
    const gompeifield::testing::FullDisk full;
    EXPECT_FALSE(store.swap("demo", loader(), "linux-x86_64", &error));
    EXPECT_NE(error.find("can't save"), std::string::npos) << error;
  }
#endif
  fs::remove_all(root() / "demo" / v1);
  EXPECT_FALSE(store.swap("demo", loader(), "linux-x86_64", &error));
  EXPECT_NE(error.find("can't read"), std::string::npos) << error;
  EXPECT_EQ(store.versions("demo")->current, v2);  // still the one that works
}

#ifndef _WIN32
TEST_F(BrokenBundleStore, SaysWhyItCantRemove) {
  install("1.0.0");
  const gompeifield::testing::Restricted readOnly(root() / "demo", 0555);
  EXPECT_FALSE(store.remove("demo", nullptr));
  EXPECT_FALSE(store.remove("demo", &error));
  EXPECT_NE(error.find("can't remove"), std::string::npos) << error;
}
#endif

TEST_F(BrokenBundleStore, ScanSkipsWhatItCantUseAndSortsTheRest) {
  for (const char* id : {"zeta", "alpha"}) {
    auto staged = store.stage(zip(toolFiles(id)), loader(), "linux-x86_64");
    ASSERT_TRUE(store.commit(std::move(*staged.staged), loader(), "linux-x86_64", &error)) << error;
  }
  install("1.0.0");
  fs::rename(root() / "demo", root() / "renamed");
  tmp.write("bundles/notes.txt", "not a tool");
  tmp.write("bundles/no-state/1.0.0/x", "");
  tmp.write("bundles/bad-state/state.json", "{not json");
  tmp.write("bundles/gone/state.json", R"({"current": "1.0.0-abc"})");

  const auto scan = store.scan(loader(), "linux-x86_64");
  ASSERT_EQ(scan.tools.size(), 2U);
  EXPECT_EQ(scan.tools[0].manifest.id, "alpha");
  EXPECT_EQ(scan.tools[1].manifest.id, "zeta");
  std::string all;
  for (const auto& e : scan.errors) {
    all += e + "\n";
  }
  EXPECT_EQ(scan.errors.size(), 4U) << all;
  EXPECT_NE(all.find("no-state: no readable state.json"), std::string::npos) << all;
  EXPECT_NE(all.find("bad-state: no readable state.json"), std::string::npos) << all;
  EXPECT_NE(all.find("can't read file"), std::string::npos) << all;
  EXPECT_NE(all.find("renamed: holds tool 'demo'"), std::string::npos) << all;
}

}  // namespace
}  // namespace gompeifield::hub
