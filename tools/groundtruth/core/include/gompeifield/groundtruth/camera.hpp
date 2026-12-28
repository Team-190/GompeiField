//
// Created by elliotscher on 12/27/26.
//

#ifndef GOMPEIFIELD_GROUNDTRUTH_CAMERA_HPP
#define GOMPEIFIELD_GROUNDTRUTH_CAMERA_HPP

#include <units/length.h>

#include <Eigen/Geometry>
#include <optional>

namespace gompeifield::groundtruth {

// The lens and sensor, in pixels: focal lengths and the image centre.
struct Intrinsics {
  double fx = 0.0, fy = 0.0, cx = 0.0, cy = 0.0;
};

// Positions in Eigen types are always in metres.
//
// The camera's own frame is OpenCV's: x right and y down in the image, z out
// of the lens.
struct Camera {
  Intrinsics intrinsics;
  Eigen::Isometry3d worldFromCamera = Eigen::Isometry3d::Identity();
};

// The pixel where the camera sees a point, or nothing if the point isn't in
// front of the camera. The pixel can be outside the image: Camera doesn't know
// the image size.
std::optional<Eigen::Vector2d> project(const Camera& camera, const Eigen::Vector3d& pointInWorld);

// The point a pixel shows, given that it's at height planeHeight (world z), or
// nothing if the camera doesn't see that height through this pixel.
std::optional<Eigen::Vector3d> unprojectToPlane(const Camera& camera, const Eigen::Vector2d& pixel,
                                                units::meter_t planeHeight);

}  // namespace gompeifield::groundtruth
#endif  // GOMPEIFIELD_GROUNDTRUTH_CAMERA_HPP
