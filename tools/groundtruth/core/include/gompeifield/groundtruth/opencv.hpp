//
// Created by elliotscher on 12/28/26.
//

#ifndef GOMPEIFIELD_GROUNDTRUTH_OPENCV_HPP
#define GOMPEIFIELD_GROUNDTRUTH_OPENCV_HPP

#include <Eigen/Geometry>
#include <opencv2/core.hpp>

#include "gompeifield/groundtruth/intrinsics.hpp"

namespace gompeifield::groundtruth {
cv::Matx33d cameraMatrix(const Intrinsics& intrinsics);
Eigen::Vector2d toVector2d(const cv::Point2d& point);

}  // namespace gompeifield::groundtruth

#endif  // GOMPEIFIELD_GROUNDTRUTH_OPENCV_HPP