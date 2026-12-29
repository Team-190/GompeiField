//
// Created by elliotscher on 12/28/26.
//

#include "gompeifield/groundtruth/detect.hpp"

#include <cstddef>
#include <opencv2/objdetect/aruco_detector.hpp>

#include "gompeifield/groundtruth/opencv.hpp"

namespace gompeifield::groundtruth {
namespace {
// CORNER_REFINE_APRILTAG counts from the pixel's corner, and Camera counts from its center.
const auto kPixelOffset = Eigen::Vector2d(0.5, 0.5);
}  // namespace
std::vector<TagDetection> detectTags(const cv::Mat& image) {
  cv::aruco::DetectorParameters detectorParameters;
  detectorParameters.cornerRefinementMethod = cv::aruco::CORNER_REFINE_APRILTAG;
  auto const detector = cv::aruco::ArucoDetector(
      cv::aruco::getPredefinedDictionary(cv::aruco::DICT_APRILTAG_36h11), detectorParameters);

  std::vector<std::vector<cv::Point2f>> corners;
  std::vector<int> ids;

  detector.detectMarkers(image, corners, ids);

  std::vector<TagDetection> tags;
  for (std::size_t i = 0; i < ids.size(); i++) {
    std::array<Eigen::Vector2d, 4> points;
    for (std::size_t j = 0; j < corners[i].size(); j++) {
      points[j] = (toVector2d(corners[i][j]) - kPixelOffset);
    }
    tags.emplace_back(ids[i], points);
  }

  return tags;
}
}  // namespace gompeifield::groundtruth