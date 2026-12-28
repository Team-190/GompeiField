# Conformance tests: the real gompeifieldd and both SDKs' FakeHubs checked
# against api/openapi.yaml, with spec-probe, a tool written from the spec
# alone. Label: conformance, integration. See README.md here.
#
# Linux only for now: spec-probe's entrypoint is a shell launcher, and on
# Windows a tool's entrypoint must be an .exe (tool bundles bring one).

add_executable(gf_fake_hub_driver fake_hub_driver.cpp)
target_link_libraries(gf_fake_hub_driver PRIVATE gompeifield::sdk_testing)
gf_target_defaults(gf_fake_hub_driver)
gf_copy_runtime_libs(gf_fake_hub_driver)

if(WIN32 OR NOT GOMPEIFIELD_TLS OR NOT GF_PYTHON_FOUND)
  return()
endif()

execute_process(
  COMMAND "${GF_PYTHON_EXECUTABLE}" -c "import jsonschema, yaml"
  RESULT_VARIABLE _gf_conformance_deps
  OUTPUT_QUIET
  ERROR_QUIET
)
if(NOT _gf_conformance_deps EQUAL 0)
  set(
    _gf_msg
    "The conformance tests need jsonschema and PyYAML in ${GF_PYTHON_EXECUTABLE} (tests/conformance/requirements.txt; scripts/setup-python.sh installs them)."
  )
  if(GOMPEIFIELD_PYTHON STREQUAL "ON")
    message(FATAL_ERROR "${_gf_msg}")
  endif()
  message(WARNING "${_gf_msg} Skipping them.")
  return()
endif()

add_test(
  NAME conformance
  COMMAND
    "${GF_PYTHON_EXECUTABLE}" -m pytest -q -p no:cacheprovider -W error::DeprecationWarning -o
    "testpaths=." "${CMAKE_CURRENT_SOURCE_DIR}"
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
)
set_tests_properties(
  conformance
  PROPERTIES
    LABELS "conformance;integration"
    TIMEOUT 300
    ENVIRONMENT
      "GF_GOMPEIFIELDD=$<TARGET_FILE:gompeifieldd>;GF_FAKE_HUB_DRIVER=$<TARGET_FILE:gf_fake_hub_driver>;GF_SDK_PYTHON_SRC=${PROJECT_SOURCE_DIR}/sdk/python/src"
)
