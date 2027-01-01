add_library(
  gompeifield_fieldradio_core
  src/config.cpp
  src/controller.cpp
  src/render.cpp
  src/router.cpp
  src/uci.cpp
)
add_library(gompeifield::fieldradio_core ALIAS gompeifield_fieldradio_core)
target_include_directories(gompeifield_fieldradio_core PUBLIC include)
target_link_libraries(
  gompeifield_fieldradio_core
  PUBLIC jsoncons
  PRIVATE gompeifield::common httplib::httplib
)
gf_target_defaults(gompeifield_fieldradio_core)

if(BUILD_TESTING)
  add_executable(
    gompeifield_fieldradio_tests
    tests/config_test.cpp
    tests/controller_test.cpp
    tests/render_test.cpp
    tests/router_test.cpp
    tests/uci_test.cpp
  )
  target_include_directories(gompeifield_fieldradio_tests PRIVATE "${PROJECT_SOURCE_DIR}/hub/tests")
  target_link_libraries(
    gompeifield_fieldradio_tests
    PRIVATE
      gompeifield::fieldradio_core
      gompeifield::common
      gompeifield::hub_tls
      httplib::httplib
      GTest::gtest_main
  )
  target_compile_definitions(
    gompeifield_fieldradio_tests
    PRIVATE
      GF_FIELDRADIO_DIR="${CMAKE_CURRENT_SOURCE_DIR}/.."
      GF_FIELDRADIO_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/tests/golden"
  )
  gf_target_defaults(gompeifield_fieldradio_tests)
  gf_copy_runtime_libs(gompeifield_fieldradio_tests)
  gtest_discover_tests(gompeifield_fieldradio_tests DISCOVERY_MODE PRE_TEST)
endif()
