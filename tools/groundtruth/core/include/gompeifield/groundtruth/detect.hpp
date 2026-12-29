//
// Created by elliotscher on 12/28/26.
//

#pragma once

#include <Eigen/Geometry>
#include <array>
#include <opencv2/core.hpp>
#include <vector>

namespace gompeifield::groundtruth {
struct TagDetection {
  int id = 0;
  // pixels, top-left, top-right, bottom-right, bottom-left
  std::array<Eigen::Vector2d, 4> corners = {Eigen::Vector2d(0, 0), Eigen::Vector2d(0, 0),
                                            Eigen::Vector2d(0, 0), Eigen::Vector2d(0, 0)};
};

std::vector<TagDetection> detectTags(const cv::Mat& image);
}  // namespace gompeifield::groundtruth
