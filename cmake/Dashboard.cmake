# The dashboard (dashboard/, a Flutter desktop app; decision D4) builds with
# Flutter, not CMake. This only adds its tests to ctest, so one ctest run
# still covers everything:
#   dashboard-unit  flutter test (logic and widgets)
#   dashboard-e2e   the app against a real hub running hellofield
#                   (Linux; scripts/test-dashboard-e2e.sh, headless under xvfb-run)
# GOMPEIFIELD_DASHBOARD: ON (Flutter required), OFF, or AUTO (when found).

set(
  GOMPEIFIELD_DASHBOARD
  AUTO
  CACHE STRING
  "Dashboard tests in ctest: ON (Flutter required), OFF, or AUTO (when flutter is on PATH)"
)
set_property(CACHE GOMPEIFIELD_DASHBOARD PROPERTY STRINGS AUTO ON OFF)

if(GOMPEIFIELD_DASHBOARD STREQUAL "OFF" OR NOT BUILD_TESTING)
  return()
endif()

find_program(GF_FLUTTER flutter)
if(NOT GF_FLUTTER)
  if(GOMPEIFIELD_DASHBOARD STREQUAL "ON")
    message(
      FATAL_ERROR
      "GOMPEIFIELD_DASHBOARD=ON but flutter isn't on PATH (versions.json toolchain.flutter)"
    )
  endif()
  message(STATUS "Dashboard tests: off (no flutter on PATH)")
  return()
endif()
message(STATUS "Dashboard tests: ${GF_FLUTTER}")

set(_gf_dashboard "${PROJECT_SOURCE_DIR}/dashboard")
# Both runs use dashboard/.dart_tool and build/, so never at the same time.
add_test(
  NAME dashboard-unit
  COMMAND "${GF_FLUTTER}" test --reporter expanded --timeout 60s
  WORKING_DIRECTORY "${_gf_dashboard}"
)
set_tests_properties(
  dashboard-unit
  PROPERTIES LABELS dashboard TIMEOUT 600 RESOURCE_LOCK flutter
)

if(NOT WIN32)
  add_test(
    NAME dashboard-e2e
    COMMAND "${PROJECT_SOURCE_DIR}/scripts/test-dashboard-e2e.sh" "${CMAKE_BINARY_DIR}"
  )
  set_tests_properties(
    dashboard-e2e
    PROPERTIES LABELS "dashboard;integration" TIMEOUT 900 RESOURCE_LOCK flutter
  )
endif()
