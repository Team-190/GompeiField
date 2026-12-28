//
// Created by elliotscher on 12/27/26.
//

#include "gompeifield/groundtruth/camera.hpp"

#include <gtest/gtest.h>
#include <units/angle.h>
#include <units/length.h>

#include <cmath>
#include <random>

namespace gompeifield::groundtruth {
namespace {

using namespace units::literals;

Camera straightDownCamera() {
  constexpr Intrinsics intrinsics(1000, 1000, 960, 600);
  Eigen::Isometry3d worldFromCamera = Eigen::Isometry3d::Identity();
  worldFromCamera.translation() = Eigen::Vector3d(2, 3, 6);
  worldFromCamera.linear().col(0) = Eigen::Vector3d(1, 0, 0);
  worldFromCamera.linear().col(1) = Eigen::Vector3d(0, -1, 0);
  worldFromCamera.linear().col(2) = Eigen::Vector3d(0, 0, -1);
  return Camera(intrinsics, worldFromCamera);
}

// Like a bridge camera: 3 m up at (0, 4), facing along the field's +x and
// tilted down by `downAngle`.
Camera tiltedCamera(units::radian_t downAngle) {
  const Eigen::Vector3d right(0, -1, 0);
  const Eigen::Vector3d forward(std::cos(downAngle.value()), 0, -std::sin(downAngle.value()));
  Camera camera = straightDownCamera();
  camera.worldFromCamera.translation() = Eigen::Vector3d(0, 4, 3);
  camera.worldFromCamera.linear().col(0) = right;
  camera.worldFromCamera.linear().col(1) = forward.cross(right);
  camera.worldFromCamera.linear().col(2) = forward;
  return camera;
}

void expectPoint(const std::optional<Eigen::Vector3d>& point, const Eigen::Vector3d& expected) {
  ASSERT_TRUE(point.has_value());
  EXPECT_NEAR(point->x(), expected.x(), 1e-9);
  EXPECT_NEAR(point->y(), expected.y(), 1e-9);
  EXPECT_NEAR(point->z(), expected.z(), 1e-9);
}

// Pixel -> point -> pixel, for pixels all over a 1920x1200 image and heights
// from the floor to 1 m.
void expectRoundTrips(const Camera& camera) {
  std::mt19937 random(190);
  std::uniform_real_distribution<double> u(0, 1920);
  std::uniform_real_distribution<double> v(0, 1200);
  std::uniform_real_distribution<double> height(0, 1);
  for (int i = 0; i < 500; ++i) {
    const Eigen::Vector2d pixel(u(random), v(random));
    const units::meter_t planeHeight{height(random)};
    const auto point = unprojectToPlane(camera, pixel, planeHeight);
    ASSERT_TRUE(point.has_value()) << "pixel " << pixel.transpose();
    EXPECT_NEAR(point->z(), planeHeight.value(), 1e-9);
    const auto back = project(camera, *point);
    ASSERT_TRUE(back.has_value()) << "point " << point->transpose();
    EXPECT_NEAR(back->x(), pixel.x(), 1e-9);
    EXPECT_NEAR(back->y(), pixel.y(), 1e-9);
  }
}

TEST(Camera, StraightDownSeesThePointBelowAtTheImageCenter) {
  Camera const camera = straightDownCamera();
  auto const pixel = project(camera, Eigen::Vector3d(2, 3, 0));
  ASSERT_TRUE(pixel.has_value());
  EXPECT_NEAR(pixel->x(), camera.intrinsics.cx, 1e-9);
  EXPECT_NEAR(pixel->y(), camera.intrinsics.cy, 1e-9);
}

TEST(Camera, PointAlongFieldXLandsRightOfCenter) {
  Camera const camera = straightDownCamera();
  auto const pixel = project(camera, Eigen::Vector3d(5, 3, 0));

  ASSERT_TRUE(pixel.has_value());
  EXPECT_NEAR(pixel->x(), camera.intrinsics.cx + 500, 1e-9);
  EXPECT_NEAR(pixel->y(), camera.intrinsics.cy, 1e-9);
}

TEST(Camera, PointAlongFieldYLandsAboveCenter) {
  Camera const camera = straightDownCamera();
  auto const pixel = project(camera, Eigen::Vector3d(2, 4.5, 0));
  ASSERT_TRUE(pixel.has_value());
  EXPECT_NEAR(pixel->x(), camera.intrinsics.cx, 1e-9);
  EXPECT_NEAR(pixel->y(), camera.intrinsics.cy - 250, 1e-9);
}

TEST(Camera, PointBehindTheCameraHasNoPixel) {
  Camera const camera = straightDownCamera();
  auto const pixel = project(camera, Eigen::Vector3d(2, 3, 8));
  EXPECT_FALSE(pixel.has_value());
}

TEST(Camera, PixelUnprojectsToTheFloor) {
  // 500 px right and 250 px up from the centre, 6 m above the floor.
  expectPoint(unprojectToPlane(straightDownCamera(), {1460, 350}, 0_m), {5, 4.5, 0});
}

TEST(Camera, AHigherPlaneIsCloserToTheCamera) {
  // The same pixel at 3 m up, half as far away: half as far to the side.
  expectPoint(unprojectToPlane(straightDownCamera(), {1460, 350}, 3_m), {3.5, 3.75, 3});
}

TEST(Camera, TiltedCameraSeesTheFloorAhead) {
  // 45 degrees down from 3 m up reaches the floor 3 m ahead.
  expectPoint(unprojectToPlane(tiltedCamera(45_deg), {960, 600}, 0_m), {3, 4, 0});
}

TEST(Camera, APlaneBehindTheCameraHasNoPoint) {
  EXPECT_FALSE(unprojectToPlane(straightDownCamera(), {1460, 350}, 7_m).has_value());
}

TEST(Camera, ALevelDirectionNeverReachesThePlane) {
  EXPECT_FALSE(unprojectToPlane(tiltedCamera(0_deg), {960, 600}, 0_m).has_value());
}

TEST(Camera, StraightDownRoundTrips) { expectRoundTrips(straightDownCamera()); }

TEST(Camera, TiltedRoundTrips) { expectRoundTrips(tiltedCamera(45_deg)); }
}  // namespace
}  // namespace gompeifield::groundtruth