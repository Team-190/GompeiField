//
// Created by elliotscher on 12/28/26.
//

#include "gompeifield/groundtruth/opencv.hpp"

namespace gompeifield::groundtruth {
cv::Matx33d cameraMatrix(const Intrinsics& intrinsics) {
  return {intrinsics.fx, 0, intrinsics.cx, 0, intrinsics.fy, intrinsics.cy, 0, 0, 1};
}

Eigen::Vector2d toVector2d(const cv::Point2d& point) { return {point.x, point.y}; }

}  // namespace gompeifield::groundtruth