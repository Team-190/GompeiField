#include "gompeifield/groundtruth/detect.hpp"

#include <gtest/gtest.h>
#include <units/angle.h>
#include <units/length.h>

#include <array>
#include <cstddef>
#include <map>
#include <vector>

#include "gompeifield/groundtruth/scene.hpp"

namespace gompeifield::groundtruth {
namespace {

using namespace units::literals;

const cv::Size kImageSize(1280, 800);

// Like a ceiling camera: 3.8 m up at (2, 3), with the field's +x to the right
// in the image.
Camera ceilingCamera() {
  Camera camera{.intrinsics = {.fx = 640, .fy = 640, .cx = 639.5, .cy = 399.5}};
  camera.worldFromCamera.translation() = Eigen::Vector3d(2, 3, 3.8);
  camera.worldFromCamera.linear().col(0) = Eigen::Vector3d(1, 0, 0);
  camera.worldFromCamera.linear().col(1) = Eigen::Vector3d(0, -1, 0);
  camera.worldFromCamera.linear().col(2) = Eigen::Vector3d(0, 0, -1);
  return camera;
}

// A 0.2 m tag lying flat 0.5 m up, like one on top of a robot, turned
// counterclockwise by `yaw` as seen from above. It's about 39 px across.
Tag robotTag(int id, double x, double y, units::radian_t yaw) {
  Tag tag{.id = id, .size = 0.2_m};
  tag.worldFromTag.translation() = Eigen::Vector3d(x, y, 0.5);
  tag.worldFromTag.rotate(Eigen::AngleAxisd(yaw.value(), Eigen::Vector3d::UnitZ()));
  return tag;
}

// How far each detected corner is from where the camera really sees it.
std::array<Eigen::Vector2d, 4> cornerErrors(const TagDetection& detection, const Tag& tag) {
  const auto corners = tagCorners(tag);
  std::array<Eigen::Vector2d, 4> errors;
  for (std::size_t i = 0; i < corners.size(); ++i) {
    errors[i] = detection.corners[i] - project(ceilingCamera(), corners[i]).value();
  }
  return errors;
}

void expectCornersNear(const TagDetection& detection, const Tag& tag) {
  const auto errors = cornerErrors(detection, tag);
  for (std::size_t i = 0; i < errors.size(); ++i) {
    EXPECT_LT(errors[i].norm(), 1) << "corner " << i << " is off by " << errors[i].transpose();
  }
}

TEST(DetectTags, FindsNothingInABlankImage) {
  EXPECT_TRUE(detectTags(renderScene(ceilingCamera(), kImageSize, {})).empty());
}

TEST(DetectTags, FindsATagsIdAndCorners) {
  const Tag tag = robotTag(190, 2.4, 3.3, 0_deg);
  const auto detections = detectTags(renderScene(ceilingCamera(), kImageSize, {tag}));
  ASSERT_EQ(detections.size(), 1U);
  EXPECT_EQ(detections[0].id, 190);
  expectCornersNear(detections[0], tag);
}

TEST(DetectTags, CornersTurnWithTheTag) {
  // The first corner is the tag's own top left, wherever that is in the image.
  for (int degrees = 0; degrees < 360; degrees += 30) {
    SCOPED_TRACE(degrees);
    const Tag tag = robotTag(190, 2.4, 3.3, units::degree_t(degrees));
    const auto detections = detectTags(renderScene(ceilingCamera(), kImageSize, {tag}));
    ASSERT_EQ(detections.size(), 1U);
    expectCornersNear(detections[0], tag);
  }
}

TEST(DetectTags, FindsEveryTagWithoutAnOffset) {
  // A full match. The detector may list them in any order.
  std::map<int, Tag> tags;
  std::vector<Tag> scene;
  for (int i = 0; i < 6; ++i) {
    const Tag tag = robotTag(101 + i, 1 + i % 3, i < 3 ? 2.5 : 3.5, units::degree_t(25 * i));
    tags.emplace(tag.id, tag);
    scene.push_back(tag);
  }

  const auto detections = detectTags(renderScene(ceilingCamera(), kImageSize, scene));
  ASSERT_EQ(detections.size(), tags.size());
  Eigen::Vector2d sum(0, 0);
  for (const auto& detection : detections) {
    SCOPED_TRACE(detection.id);
    const auto found = tags.extract(detection.id);
    ASSERT_FALSE(found.empty()) << "not in the scene, or found twice";
    expectCornersNear(detection, found.mapped());
    for (const auto& error : cornerErrors(detection, found.mapped())) {
      sum += error;
    }
  }

  // Each corner is off by a little in its own direction. An error they all
  // share means pixels are counted from the wrong place.
  const Eigen::Vector2d mean = sum / (4.0 * static_cast<double>(detections.size()));
  EXPECT_NEAR(mean.x(), 0, 0.25);
  EXPECT_NEAR(mean.y(), 0, 0.25);
}

}  // namespace
}  // namespace gompeifield::groundtruth
