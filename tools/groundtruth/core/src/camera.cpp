#include "gompeifield/groundtruth/camera.hpp"

#include <cmath>
#include <opencv2/calib3d.hpp>
#include <vector>

namespace gompeifield::groundtruth {
namespace {

cv::Matx33d cameraMatrix(const Intrinsics& intrinsics) {
  return {intrinsics.fx, 0, intrinsics.cx, 0, intrinsics.fy, intrinsics.cy, 0, 0, 1};
}

}  // namespace

std::optional<Eigen::Vector2d> project(const Camera& camera, const Eigen::Vector3d& pointInWorld) {
  const Eigen::Vector3d pointInCamera = camera.worldFromCamera.inverse() * pointInWorld;
  // OpenCV doesn't check this: it gives points behind the camera a pixel too.
  if (pointInCamera.z() <= 0) {
    return std::nullopt;
  }

  // The point is already in the camera's frame, so OpenCV gets no pose.
  const std::vector<cv::Point3d> points{{pointInCamera.x(), pointInCamera.y(), pointInCamera.z()}};
  const cv::Vec3d noRotation(0, 0, 0);
  const cv::Vec3d noTranslation(0, 0, 0);
  std::vector<cv::Point2d> pixels;
  cv::projectPoints(points, noRotation, noTranslation, cameraMatrix(camera.intrinsics),
                    cv::noArray(), pixels);
  return Eigen::Vector2d(pixels[0].x, pixels[0].y);
}

std::optional<Eigen::Vector3d> unprojectToPlane(const Camera& camera, const Eigen::Vector2d& pixel,
                                                units::meter_t planeHeight) {
  // The pixel as a direction in the camera's frame, at a depth of 1.
  const std::vector<cv::Point2d> pixels{{pixel.x(), pixel.y()}};
  std::vector<cv::Point2d> normalized;
  cv::undistortPoints(pixels, normalized, cameraMatrix(camera.intrinsics), cv::noArray());
  const Eigen::Vector3d directionInCamera(normalized[0].x, normalized[0].y, 1);

  // Walk from the camera along that direction until the height is reached.
  const Eigen::Vector3d cameraPosition = camera.worldFromCamera.translation();
  const Eigen::Vector3d directionInWorld = camera.worldFromCamera.linear() * directionInCamera;
  const double distance = (planeHeight.value() - cameraPosition.z()) / directionInWorld.z();
  // Not finite: the direction runs level with the plane. Not positive: the
  // plane is behind the camera, or the camera is in it.
  if (!std::isfinite(distance) || distance <= 0) {
    return std::nullopt;
  }
  return cameraPosition + distance * directionInWorld;
}

}  // namespace gompeifield::groundtruth
