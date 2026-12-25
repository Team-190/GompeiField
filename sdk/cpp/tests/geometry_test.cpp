#include "gompeifield/sdk/geometry.hpp"

#include <gtest/gtest.h>

#include <array>
#include <numbers>
#include <string>
#include <vector>

namespace gompeifield::sdk {
namespace {

TEST(Geometry, Pose2dPacksLikeWpilib) {
  const auto pose = Pose2d::of(1.5, -2.25, std::numbers::pi / 2);
  std::array<uint8_t, 24> bytes{};
  wpi::PackStruct(bytes, pose);
  // x = 1.5 is 0x3FF8000000000000, little-endian.
  EXPECT_EQ(bytes[7], 0x3F);
  EXPECT_EQ(bytes[6], 0xF8);
  const auto back = wpi::UnpackStruct<Pose2d>(bytes);
  EXPECT_EQ(back.translation.x, 1.5);
  EXPECT_EQ(back.translation.y, -2.25);
  EXPECT_DOUBLE_EQ(back.rotation.radians, std::numbers::pi / 2);
}

TEST(Geometry, SchemasMatchWpilib) {
  std::vector<std::string> nested;
  wpi::ForEachStructSchema<Pose3d>([&](std::string_view name, std::string_view schema) {
    nested.push_back(std::string(name) + "=" + std::string(schema));
  });
  EXPECT_EQ(nested, (std::vector<std::string>{
                        "struct:Translation3d=double x;double y;double z",
                        "struct:Quaternion=double w;double x;double y;double z",
                        "struct:Rotation3d=Quaternion q",
                        "struct:Pose3d=Translation3d translation;Rotation3d rotation"}));
  EXPECT_EQ(wpi::Struct<Pose2d>::GetSchema(), "Translation2d translation;Rotation2d rotation");
}

TEST(Geometry, Rotation3dFromYawIsAboutZ) {
  const auto r = Rotation3d::fromRollPitchYaw(0, 0, std::numbers::pi / 2);
  EXPECT_NEAR(r.q.w, std::cos(std::numbers::pi / 4), 1e-12);
  EXPECT_NEAR(r.q.x, 0, 1e-12);
  EXPECT_NEAR(r.q.y, 0, 1e-12);
  EXPECT_NEAR(r.q.z, std::sin(std::numbers::pi / 4), 1e-12);
  Pose3d pose{{1, 2, 3}, r};
  std::array<uint8_t, 56> bytes{};
  wpi::PackStruct(bytes, pose);
  const auto back = wpi::UnpackStruct<Pose3d>(bytes);
  EXPECT_EQ(back.translation.z, 3);
  EXPECT_DOUBLE_EQ(back.rotation.q.z, r.q.z);
}

}  // namespace
}  // namespace gompeifield::sdk
