add_executable(gf_process_helper helpers/process_helper.cpp)
gf_target_defaults(gf_process_helper)

add_executable(
  gompeifield_hub_tests
  auth_test.cpp
  bundle_test.cpp
  config_store_test.cpp
  crypto_test.cpp
  dependency_order_test.cpp
  duration_test.cpp
  hub_config_test.cpp
  log_store_test.cpp
  manifest_test.cpp
  process_test.cpp
  registry_test.cpp
  tool_supervisor_test.cpp
  util_test.cpp
)
target_link_libraries(gompeifield_hub_tests PRIVATE gompeifield::hub_core miniz GTest::gtest_main)
target_compile_definitions(
  gompeifield_hub_tests
  PRIVATE
    GF_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
    GF_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
    GF_PROCESS_HELPER="$<TARGET_FILE:gf_process_helper>"
)
add_dependencies(gompeifield_hub_tests gf_process_helper)
gf_target_defaults(gompeifield_hub_tests)
gtest_discover_tests(gompeifield_hub_tests DISCOVERY_MODE PRE_TEST)

# CLI checks: every manifest in the repo must validate, and a broken one must not.
file(
  GLOB_RECURSE GF_REPO_MANIFESTS
  CONFIGURE_DEPENDS
  "${PROJECT_SOURCE_DIR}/tools/*/gompeifield-tool.toml"
)
add_test(
  NAME cli.validate-repo-manifests
  COMMAND gompeifieldd --validate-manifest ${GF_REPO_MANIFESTS}
)
add_test(
  NAME cli.rejects-invalid-manifest
  COMMAND
    gompeifieldd --validate-manifest
    "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/invalid-missing-entrypoint.toml"
)
set_tests_properties(cli.rejects-invalid-manifest PROPERTIES WILL_FAIL TRUE)
add_test(NAME cli.version COMMAND gompeifieldd --version)
set_tests_properties(
  cli.version
  PROPERTIES PASS_REGULAR_EXPRESSION "gompeifieldd ${PROJECT_VERSION}"
)

# Integration tests: a real gompeifieldd supervising gf-test-tool processes,
# driven over HTTP, WebSocket and NT4. Label: integration.
add_executable(gf_test_tool integration/test_tool.cpp)
target_link_libraries(gf_test_tool PRIVATE gompeifield::hub_core httplib::httplib wpilib::ntcore)
gf_target_defaults(gf_test_tool)
gf_copy_runtime_libs(gf_test_tool)
set_target_properties(gf_test_tool PROPERTIES OUTPUT_NAME gf-test-tool)

add_executable(
  gompeifield_integration_tests
  integration/hub_integration_test.cpp
  integration/bundle_integration_test.cpp
  integration/hub_errors_test.cpp
)
target_link_libraries(
  gompeifield_integration_tests
  PRIVATE gompeifield::hub_core httplib::httplib wpilib::ntcore GTest::gtest_main
)
target_compile_definitions(
  gompeifield_integration_tests
  PRIVATE GF_GOMPEIFIELDD="$<TARGET_FILE:gompeifieldd>" GF_TEST_TOOL="$<TARGET_FILE:gf_test_tool>"
)
gf_target_defaults(gompeifield_integration_tests)
gf_copy_runtime_libs(gompeifield_integration_tests)
# Test specs use designated initializers that leave fields at their defaults.
if(NOT MSVC)
  target_compile_options(gompeifield_integration_tests PRIVATE -Wno-missing-field-initializers)
endif()
add_dependencies(gompeifield_integration_tests gompeifieldd gf_test_tool)
if(GOMPEIFIELD_TLS)
  target_link_libraries(gompeifield_integration_tests PRIVATE gompeifield::hub_tls)
endif()
gtest_discover_tests(
  gompeifield_integration_tests
  DISCOVERY_MODE PRE_TEST
  PROPERTIES LABELS integration TIMEOUT 120
)

if(GOMPEIFIELD_TLS)
  target_sources(gompeifield_hub_tests PRIVATE certificate_test.cpp)
  target_link_libraries(gompeifield_hub_tests PRIVATE gompeifield::hub_tls)
endif()

# The hub's config file, systemd's notify protocol and the gompeifield CLI,
# against a real hub running the C++ hellofield (POSIX shell; the Windows
# service is covered by packaging/tests/smoke-msi.ps1).
find_program(GF_PYTHON3 NAMES python3 python)
if(NOT WIN32 AND GOMPEIFIELD_TLS AND GF_PYTHON3)
  add_test(
    NAME cli.gompeifield
    COMMAND
      "${CMAKE_CURRENT_SOURCE_DIR}/integration/cli_test.sh" $<TARGET_FILE:gompeifieldd>
      $<TARGET_FILE:gompeifield_cli> "${CMAKE_BINARY_DIR}/tools/cpp" "${GF_PYTHON3}"
  )
  set_tests_properties(cli.gompeifield PROPERTIES LABELS integration TIMEOUT 180)
  add_test(
    NAME cli.errors
    COMMAND
      "${CMAKE_CURRENT_SOURCE_DIR}/integration/cli_errors_test.sh" $<TARGET_FILE:gompeifieldd>
      $<TARGET_FILE:gompeifield_cli> "${GF_PYTHON3}"
  )
  set_tests_properties(cli.errors PROPERTIES LABELS integration TIMEOUT 120)
endif()
