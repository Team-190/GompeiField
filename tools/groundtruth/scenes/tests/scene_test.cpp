//
// Created by elliotscher on 12/27/26.
//
#include "gompeifield/groundtruth/scene.hpp"

#include <gtest/gtest.h>
#include <units/angle.h>
#include <units/length.h>

#include <cstddef>
#include <cstdint>

namespace gompeifield::groundtruth {
namespace {

using namespace units::literals;

const cv::Size kImageSize(1920, 1200);

// 6 m up at (2, 3), with the field's +x to the right in the image.
Camera straightDownCamera() {
  Camera camera{.intrinsics = {.fx = 1000, .fy = 1000, .cx = 960, .cy = 600}};
  camera.worldFromCamera.translation() = Eigen::Vector3d(2, 3, 6);
  camera.worldFromCamera.linear().col(0) = Eigen::Vector3d(1, 0, 0);
  camera.worldFromCamera.linear().col(1) = Eigen::Vector3d(0, -1, 0);
  camera.worldFromCamera.linear().col(2) = Eigen::Vector3d(0, 0, -1);
  return camera;
}

int grey(const cv::Mat& image, int x, int y) { return image.at<std::uint8_t>(y, x); }

// A 0.2 m tag lying flat at (2, 3, 0.5), like one on top of a robot, turned
// counterclockwise by `yaw` as seen from above.
Tag flatTag(units::radian_t yaw) {
  Tag tag{.id = 101, .size = 0.2_m};
  tag.worldFromTag.translation() = Eigen::Vector3d(2, 3, 0.5);
  tag.worldFromTag.rotate(Eigen::AngleAxisd(yaw.value(), Eigen::Vector3d::UnitZ()));
  return tag;
}

void expectCorners(const Tag& tag, const std::array<Eigen::Vector3d, 4>& expected) {
  const auto corners = tagCorners(tag);
  for (std::size_t i = 0; i < corners.size(); ++i) {
    EXPECT_NEAR((corners[i] - expected[i]).norm(), 0, 1e-9)
        << "corner " << i << " is at " << corners[i].transpose();
  }
}

TEST(TagCorners, StartAtTheTopLeftAndGoClockwise) {
  expectCorners(flatTag(0_deg),
                {{{1.9, 3.1, 0.5}, {2.1, 3.1, 0.5}, {2.1, 2.9, 0.5}, {1.9, 2.9, 0.5}}});
}

TEST(TagCorners, TurnWithTheTag) {
  // A quarter turn counterclockwise takes the top-left corner to where the
  // bottom-left one was.
  expectCorners(flatTag(90_deg),
                {{{1.9, 2.9, 0.5}, {1.9, 3.1, 0.5}, {2.1, 3.1, 0.5}, {2.1, 2.9, 0.5}}});
}

TEST(RenderScene, IsWhiteWithoutTags) {
  const cv::Mat image = renderScene(straightDownCamera(), kImageSize, {});
  EXPECT_EQ(image.size(), kImageSize);
  ASSERT_EQ(image.type(), CV_8UC1);
  EXPECT_EQ(cv::countNonZero(image != 255), 0);
}

TEST(RenderScene, DrawsTheTagWhereTheCameraSeesIt) {
  const cv::Mat image = renderScene(straightDownCamera(), kImageSize, {flatTag(0_deg)});
  // 0.2 m seen from 5.5 m away is 36.4 px, so the tag covers x = 941.8 to 978.2
  // and y = 581.8 to 618.2, with a black border 4.5 px wide.
  EXPECT_EQ(grey(image, 940, 600), 255);
  EXPECT_EQ(grey(image, 943, 600), 0);
  EXPECT_EQ(grey(image, 977, 600), 0);
  EXPECT_EQ(grey(image, 980, 600), 255);
  EXPECT_EQ(grey(image, 960, 580), 255);
  EXPECT_EQ(grey(image, 960, 583), 0);
  EXPECT_EQ(grey(image, 960, 617), 0);
  EXPECT_EQ(grey(image, 960, 620), 255);
}

TEST(RenderScene, LaterTagsKeepTheEarlierOnes) {
  Tag second = flatTag(0_deg);
  second.worldFromTag.translation().x() += 0.55;  // 100 px to the right
  const cv::Mat image = renderScene(straightDownCamera(), kImageSize, {flatTag(0_deg), second});
  EXPECT_EQ(grey(image, 943, 600), 0);
  EXPECT_EQ(grey(image, 1043, 600), 0);
}

TEST(RenderScene, LeavesOutATagBehindTheCamera) {
  Tag tag = flatTag(0_deg);
  tag.worldFromTag.translation().z() = 7;
  const cv::Mat image = renderScene(straightDownCamera(), kImageSize, {tag});
  EXPECT_EQ(cv::countNonZero(image != 255), 0);
}

}  // namespace
}  // namespace gompeifield::groundtruth
