add_library(gompeifield_groundtruth_scenes src/scene.cpp)
add_library(gompeifield::groundtruth_scenes ALIAS gompeifield_groundtruth_scenes)
target_include_directories(gompeifield_groundtruth_scenes PUBLIC include)
target_link_libraries(
  gompeifield_groundtruth_scenes
  PUBLIC gompeifield::groundtruth_core
  PUBLIC opencv::core
  PRIVATE opencv::imgproc
  PRIVATE opencv::objdetect
)
gf_target_defaults(gompeifield_groundtruth_scenes)

if(BUILD_TESTING)
  add_executable(gompeifield_groundtruth_scenes_tests tests/scene_test.cpp)
  target_link_libraries(
    gompeifield_groundtruth_scenes_tests
    PRIVATE gompeifield::groundtruth_scenes GTest::gtest_main
  )
  gf_copy_opencv_libs(gompeifield_groundtruth_scenes_tests)
  gf_target_defaults(gompeifield_groundtruth_scenes_tests)
  gtest_discover_tests(gompeifield_groundtruth_scenes_tests DISCOVERY_MODE PRE_TEST)
endif()
