//
// Created by elliotscher on 12/27/26.
//

#ifndef GOMPEIFIELD_GROUNDTRUTH_SCENE_HPP
#define GOMPEIFIELD_GROUNDTRUTH_SCENE_HPP

#include <units/length.h>

#include <Eigen/Geometry>
#include <array>
#include <opencv2/core.hpp>
#include <vector>

#include "gompeifield/groundtruth/camera.hpp"

namespace gompeifield::groundtruth {

// An AprilTag somewhere on the field. In the tag's own frame the origin is its
// centre, x points right and y up as you read it, and z comes out of its face,
// so an unrotated tag lies flat, facing the ceiling.
struct Tag {
  int id = 0;
  units::meter_t size{0.0};  // across the black square
  Eigen::Isometry3d worldFromTag = Eigen::Isometry3d::Identity();
};

// The corners of the tag's black square in the world: top-left, top-right,
// bottom-right, bottom-left, the order OpenCV's detector uses.
std::array<Eigen::Vector3d, 4> tagCorners(const Tag& tag);

cv::Mat renderScene(const Camera& camera, cv::Size imageSize, const std::vector<Tag>& tags);
}  // namespace gompeifield::groundtruth

#endif  // GOMPEIFIELD_GROUNDTRUTH_SCENE_HPP
