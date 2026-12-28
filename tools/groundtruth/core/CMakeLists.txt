add_library(gompeifield_groundtruth_core src/camera.cpp)
add_library(gompeifield::groundtruth_core ALIAS gompeifield_groundtruth_core)
target_include_directories(gompeifield_groundtruth_core PUBLIC include)
target_link_libraries(
  gompeifield_groundtruth_core
  PUBLIC Eigen3::Eigen wpilib::units
  PRIVATE opencv::calib3d
)
gf_target_defaults(gompeifield_groundtruth_core)

if(BUILD_TESTING)
  add_executable(gompeifield_groundtruth_tests tests/camera_test.cpp)
  target_link_libraries(
    gompeifield_groundtruth_tests
    PRIVATE gompeifield::groundtruth_core opencv::calib3d GTest::gtest_main
  )
  gf_copy_opencv_libs(gompeifield_groundtruth_tests)
  gf_target_defaults(gompeifield_groundtruth_tests)
  gtest_discover_tests(gompeifield_groundtruth_tests DISCOVERY_MODE PRE_TEST)
endif()
