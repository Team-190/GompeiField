#include <gtest/gtest.h>

#include <filesystem>
#include <map>
#include <string>

#include "gompeifield/sdk/errors.hpp"
#include "gompeifield/sdk/geometry.hpp"
#include "gompeifield/sdk/manifest.hpp"
#include "gompeifield/sdk/nt.hpp"
#include "gompeifield/util/crypto.hpp"
#include "gompeifield/util/files.hpp"

namespace gompeifield::sdk {
namespace {

const std::filesystem::path kManifest =
    std::filesystem::path(GF_SDK_FIXTURES) / "sdk-test" / "gompeifield-tool.toml";

TEST(Manifest, ReadsWhatTheSdkChecks) {
  const auto info = ManifestInfo::load(kManifest);
  EXPECT_EQ(info.id, "sdk-test");
  EXPECT_EQ(info.sha256, util::toHex(util::sha256(*util::readFile(kManifest))));
  EXPECT_EQ(info.publishes.at("/GompeiField/sdk-test/counter"), "int");
  EXPECT_EQ(info.publishes.at("/GompeiField/sdk-test/poses"), "struct:Pose3d[]");
  EXPECT_EQ(info.subscribes.at("/GompeiField/hub/field/version"), "int");
  EXPECT_EQ(info.actions, (std::set<std::string>{"boom", "echo", "unhandled"}));
  EXPECT_THROW(ManifestInfo::load("does-not-exist.toml"), SdkError);
}

TEST(Manifest, RejectsBrokenFilesAndSkipsBrokenTopics) {
  const auto file = std::filesystem::temp_directory_path() /
                    ("gf-manifest-test-" + util::randomToken(6) + ".toml");
  const auto load = [&](const char* text) {
    EXPECT_TRUE(util::writeFileAtomic(file, text));
    return ManifestInfo::load(file);
  };
  EXPECT_THROW(load("[tool"), SdkError);
  EXPECT_THROW(load("[tool]\nname = \"No id\"\n"), SdkError);
  const auto info = load(
      "actions = [5, {label = \"No id\"}, {id = \"go\"}]\n[tool]\nid = \"t1\"\n[nt]\n"
      "publishes = [5, {topic = \"b\"}, {type = \"int\"}, {topic = \"a\", type = \"int\"}]\n");
  EXPECT_EQ(info.actions, (std::set<std::string>{"go"}));
  EXPECT_EQ(info.publishes, (std::map<std::string, std::string>{{"/GompeiField/t1/a", "int"}}));
  std::filesystem::remove(file);
}

TEST(Manifest, ResolvesTopics) {
  EXPECT_EQ(resolveTopic("t1", "a/b"), "/GompeiField/t1/a/b");
  EXPECT_EQ(resolveTopic("t1", "/Other/x"), "/Other/x");
  EXPECT_EQ(resolveTopic("t1", ""), "/GompeiField/t1/");
}

class NtTest : public ::testing::Test {
 protected:
  void SetUp() override {
    const auto info = ManifestInfo::load(kManifest);
    instance_ = nt::NetworkTableInstance::Create();
    nt_ = std::make_unique<Nt>(instance_, info.id, info.publishes, info.subscribes);
  }
  void TearDown() override {
    nt_.reset();
    nt::NetworkTableInstance::Destroy(instance_);
  }
  nt::NetworkTableInstance instance_;
  std::unique_ptr<Nt> nt_;
};

TEST_F(NtTest, PublishesOnlyWhatTheManifestDeclares) {
  auto counter = nt_->publishInt("counter");
  counter.Set(3);
  EXPECT_EQ(nt_->instance().GetHandle(), instance_.GetHandle());
  EXPECT_EQ(instance_.GetIntegerTopic("/GompeiField/sdk-test/counter").GetEntry(0).Get(), 3);
  auto pose = nt_->publishStruct<Pose2d>("pose");
  auto poses = nt_->publishStructArray<Pose3d>("poses");
  auto names = nt_->publish("names", "string[]");
  EXPECT_EQ(instance_.GetTopic("/GompeiField/sdk-test/pose").GetTypeString(), "struct:Pose2d");
  auto version = nt_->subscribeInt("/GompeiField/hub/field/version");

  try {
    (void)nt_->publishInt("undeclared");
    FAIL() << "expected SdkError";
  } catch (const SdkError& e) {
    EXPECT_NE(std::string(e.what()).find("/GompeiField/sdk-test/undeclared"), std::string::npos);
  }
  EXPECT_THROW((void)nt_->publishDouble("counter"), SdkError);       // declared as int
  EXPECT_THROW((void)nt_->publishStruct<Pose3d>("pose"), SdkError);  // declared as Pose2d
  EXPECT_THROW((void)nt_->subscribeInt("counter"), SdkError);        // not a subscription
}

TEST_F(NtTest, HasEveryBasicType) {
  const std::map<std::string, std::string> topics{
      {"/t/d", "double"}, {"/t/b", "boolean"}, {"/t/s", "string"}, {"/t/a", "double[]"}};
  Nt nt(instance_, "t", topics, topics);
  auto d = nt.subscribeDouble("/t/d", 0.5);
  auto b = nt.subscribeBoolean("/t/b", true);
  auto s = nt.subscribeString("/t/s", "none");
  auto a = nt.subscribe("/t/a", "double[]");
  EXPECT_EQ(d.Get(), 0.5);
  EXPECT_TRUE(b.Get());
  EXPECT_EQ(s.Get(), "none");
  auto publishD = nt.publishDouble("/t/d");
  auto publishB = nt.publishBoolean("/t/b");
  auto publishS = nt.publishString("/t/s");
  auto publishA = nt.publish("/t/a", "double[]");
  publishD.Set(1.5);
  publishB.Set(false);
  publishS.Set("some");
  publishA.SetDoubleArray({{1.0, 2.0}});
  EXPECT_EQ(d.Get(), 1.5);
  EXPECT_FALSE(b.Get());
  EXPECT_EQ(s.Get(), "some");
  EXPECT_EQ(a.GetDoubleArray({}).size(), 2U);
}

}  // namespace
}  // namespace gompeifield::sdk
