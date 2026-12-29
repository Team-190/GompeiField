//
// Created by elliotscher on 12/28/26.
//

#ifndef GOMPEIFIELD_GROUNDTRUTH_INTRINSICS_HPP
#define GOMPEIFIELD_GROUNDTRUTH_INTRINSICS_HPP

namespace gompeifield::groundtruth {

// The lens and sensor, in pixels: focal lengths and the image centre.
struct Intrinsics {
  double fx = 0.0, fy = 0.0, cx = 0.0, cy = 0.0;
};
}  // namespace gompeifield::groundtruth

#endif  // GOMPEIFIELD_GROUNDTRUTH_INTRINSICS_HPP
