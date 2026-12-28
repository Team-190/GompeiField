//
// Created by elliotscher on 12/27/26.
//
#include "gompeifield/groundtruth/scene.hpp"

#include <opencv2/imgproc.hpp>
#include <opencv2/objdetect/aruco_dictionary.hpp>

namespace {
// The flat picture of a tag, before it's drawn into the scene. A 36h11 tag's
// black square is 8 cells across, so each cell is 10 pixels.
constexpr int kPictureSize = 8 * 10;
}  // namespace

namespace gompeifield::groundtruth {

std::array<Eigen::Vector3d, 4> tagCorners(const Tag& tag) {
  const double half = tag.size.value() / 2.0;
  return {
      tag.worldFromTag * Eigen::Vector3d(-half, half, 0),
      tag.worldFromTag * Eigen::Vector3d(half, half, 0),
      tag.worldFromTag * Eigen::Vector3d(half, -half, 0),
      tag.worldFromTag * Eigen::Vector3d(-half, -half, 0),
  };
}

cv::Mat renderScene(const Camera& camera, const cv::Size imageSize, const std::vector<Tag>& tags) {
  auto image = cv::Mat(imageSize, CV_8UC1, cv::Scalar(255));
  cv::aruco::Dictionary const dictionary =
      cv::aruco::getPredefinedDictionary(cv::aruco::DICT_APRILTAG_36h11);
  for (const auto& tag : tags) {
    std::vector<cv::Point2f> corners;
    for (const auto& corner : tagCorners(tag)) {
      if (std::optional<Eigen::Vector2d> const projected = project(camera, corner);
          projected.has_value()) {
        corners.emplace_back(static_cast<float>(projected->x()),
                             static_cast<float>(projected->y()));
      }
    }
    if (corners.size() != 4) {
      continue;
    }
    cv::Mat picture;
    dictionary.generateImageMarker(tag.id, kPictureSize, picture);

    constexpr float kNear = -0.5f;
    constexpr float kFar = kPictureSize - 0.5f;

    const std::vector pictureCorners = {
        cv::Point2f(kNear, kNear),
        cv::Point2f(kFar, kNear),
        cv::Point2f(kFar, kFar),
        cv::Point2f(kNear, kFar),
    };
    const cv::Mat transform = cv::getPerspectiveTransform(pictureCorners, corners);
    cv::warpPerspective(picture, image, transform, imageSize, cv::INTER_LINEAR,
                        cv::BORDER_TRANSPARENT);
  }
  return image;
}
}  // namespace gompeifield::groundtruth
