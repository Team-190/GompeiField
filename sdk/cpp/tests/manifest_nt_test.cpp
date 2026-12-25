#include <gtest/gtest.h>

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

TEST(Manifest, ResolvesTopics) {
  EXPECT_EQ(resolveTopic("t1", "a/b"), "/GompeiField/t1/a/b");
  EXPECT_EQ(resolveTopic("t1", "/Other/x"), "/Other/x");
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

}  // namespace
}  // namespace gompeifield::sdk
