# gompeifield-sdk-cpp (docs/TOOL-SDK.md): the tool side of the contract.
#   gompeifield::sdk          what a tool links
#   gompeifield::sdk_testing  FakeHub, for testing a tool without a real hub

add_library(gompeifield_sdk STATIC src/environment.cpp src/manifest.cpp src/nt.cpp src/tool.cpp)
add_library(gompeifield::sdk ALIAS gompeifield_sdk)
target_include_directories(gompeifield_sdk PUBLIC include)
find_package(Threads REQUIRED)
target_link_libraries(
  gompeifield_sdk
  PUBLIC jsoncons wpilib::ntcore Threads::Threads
  PRIVATE gompeifield::common tomlplusplus::tomlplusplus httplib::httplib
)
gf_target_defaults(gompeifield_sdk)

add_library(gompeifield_sdk_testing STATIC src/fake_hub.cpp)
add_library(gompeifield::sdk_testing ALIAS gompeifield_sdk_testing)
target_link_libraries(
  gompeifield_sdk_testing
  PUBLIC gompeifield::sdk
  PRIVATE gompeifield::common httplib::httplib
)
gf_target_defaults(gompeifield_sdk_testing)

if(BUILD_TESTING)
  add_executable(
    gompeifield_sdk_tests
    tests/environment_test.cpp
    tests/fake_hub_test.cpp
    tests/geometry_test.cpp
    tests/manifest_nt_test.cpp
    tests/tool_test.cpp
  )
  target_link_libraries(
    gompeifield_sdk_tests
    PRIVATE gompeifield::sdk_testing gompeifield::common httplib::httplib GTest::gtest_main
  )
  target_compile_definitions(
    gompeifield_sdk_tests
    PRIVATE GF_SDK_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures"
  )
  gf_target_defaults(gompeifield_sdk_tests)
  gf_copy_runtime_libs(gompeifield_sdk_tests)
  include(GoogleTest)
  gtest_discover_tests(gompeifield_sdk_tests DISCOVERY_MODE PRE_TEST PROPERTIES LABELS sdk)
endif()
