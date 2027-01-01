# Contract tests: every build of hellofield (C++ and, where there's a Python
# environment, Python) runs under the real gompeifieldd, over HTTPS, and must
# behave the same: register, publish exactly the manifest's NT topics, follow
# config, answer its action, and stop cleanly. Labels: contract, integration.

add_executable(gompeifield_contract_tests hellofield_contract_test.cpp)
target_include_directories(
  gompeifield_contract_tests
  PRIVATE "${PROJECT_SOURCE_DIR}/hub/tests" "${PROJECT_SOURCE_DIR}/hub/tests/integration"
)
target_link_libraries(
  gompeifield_contract_tests
  PRIVATE gompeifield::hub_core gompeifield::sdk httplib::httplib wpilib::ntcore GTest::gtest_main
)
if(GOMPEIFIELD_TLS)
  target_link_libraries(gompeifield_contract_tests PRIVATE gompeifield::hub_tls)
endif()
target_compile_definitions(
  gompeifield_contract_tests
  PRIVATE
    GF_GOMPEIFIELDD="$<TARGET_FILE:gompeifieldd>"
    GF_TEST_TOOL="$<TARGET_FILE:gf_test_tool>"
    GF_HELLOFIELD_CPP="${CMAKE_BINARY_DIR}/tools/cpp/hellofield"
)
add_dependencies(gompeifield_contract_tests gompeifieldd gf_test_tool hellofield_cpp)
if(GF_PYTHON_FOUND)
  # Run by the hub's Python runtime, as an installed hub runs it.
  target_compile_definitions(
    gompeifield_contract_tests
    PRIVATE
      GF_HELLOFIELD_PYTHON="${CMAKE_BINARY_DIR}/tools/python/hellofield"
      GF_PYTHON_EXE="${GF_PYTHON_EXECUTABLE}"
      GF_PYTHON_SDK_SRC="${GF_PYTHON_SDK_SRC}"
      GF_HELLOFIELD_PYTHON_BUNDLE="${GF_HELLOFIELD_PYTHON_BUNDLE}"
  )
  add_dependencies(gompeifield_contract_tests hellofield_python_bundle)
  add_dependencies(gompeifield_contract_tests hellofield_python)
endif()
if(TARGET fieldradio)
  target_sources(gompeifield_contract_tests PRIVATE fieldradio_contract_test.cpp)
  target_include_directories(
    gompeifield_contract_tests
    PRIVATE "${PROJECT_SOURCE_DIR}/tools/fieldradio/core/tests"
  )
  target_link_libraries(
    gompeifield_contract_tests
    PRIVATE gompeifield::fieldradio_core gompeifield::common
  )
  target_compile_definitions(
    gompeifield_contract_tests
    PRIVATE
      GF_FIELDRADIO="${CMAKE_BINARY_DIR}/tools/cpp/fieldradio"
      GF_FIELDRADIO_GOLDEN="${PROJECT_SOURCE_DIR}/tools/fieldradio/core/tests/golden"
  )
  add_dependencies(gompeifield_contract_tests fieldradio)
endif()
gf_target_defaults(gompeifield_contract_tests)
gf_copy_runtime_libs(gompeifield_contract_tests)
if(NOT MSVC)
  target_compile_options(gompeifield_contract_tests PRIVATE -Wno-missing-field-initializers)
endif()
include(GoogleTest)
gtest_discover_tests(
  gompeifield_contract_tests
  DISCOVERY_MODE PRE_TEST
  PROPERTIES LABELS "contract;integration" TIMEOUT 180
)

# Started by hand, without the hub's environment: a plain message and exit 1.
add_test(NAME hellofield.cpp.by_hand COMMAND hellofield_cpp)
set(_gf_by_hand hellofield.cpp.by_hand)
if(TARGET fieldradio)
  add_test(NAME fieldradio.by_hand COMMAND fieldradio)
  list(APPEND _gf_by_hand fieldradio.by_hand)
endif()
if(GF_PYTHON_FOUND)
  add_test(
    NAME hellofield.python.by_hand
    COMMAND "${GF_PYTHON_EXECUTABLE}" "${CMAKE_BINARY_DIR}/tools/python/hellofield/hellofield.py"
  )
  set_tests_properties(
    hellofield.python.by_hand
    PROPERTIES ENVIRONMENT "PYTHONPATH=${GF_PYTHON_SDK_SRC}"
  )
  list(APPEND _gf_by_hand hellofield.python.by_hand)
endif()
set_tests_properties(
  ${_gf_by_hand}
  PROPERTIES
    LABELS contract
    PASS_REGULAR_EXPRESSION "(hellofield|fieldradio): .*GOMPEIFIELD_HUB_URL"
    ENVIRONMENT_MODIFICATION "GOMPEIFIELD_HUB_URL=unset:"
)
