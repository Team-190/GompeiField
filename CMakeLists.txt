cmake_minimum_required(VERSION 3.28)

project(GompeiField VERSION 0.1.0 DESCRIPTION "FRC field toolsuite: hub and tools" LANGUAGES CXX)

# Toolchain and dependency versions all come from versions.json.
include(cmake/Versions.cmake)

option(
  GOMPEIFIELD_COVERAGE
  "Count which lines and branches the tests run (Clang; see scripts/coverage.sh)"
  OFF
)

set(CMAKE_CXX_STANDARD ${GF_CXX_STANDARD})
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(GOMPEIFIELD_COVERAGE)
  if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(
      FATAL_ERROR
      "GOMPEIFIELD_COVERAGE needs Clang: use the linux-coverage or windows-coverage preset"
    )
  endif()
  if(WIN32)
    get_filename_component(_gf_clang_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
    execute_process(
      COMMAND "${_gf_clang_bin}/clang" -print-resource-dir
      OUTPUT_VARIABLE _gf_clang_resources
      OUTPUT_STRIP_TRAILING_WHITESPACE
      COMMAND_ERROR_IS_FATAL ANY
    )
    file(TO_CMAKE_PATH "${_gf_clang_resources}/lib/windows" GF_CLANG_RUNTIME_DIR)
  endif()
endif()
# No C++20 modules here; skip the dependency scan.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

option(GOMPEIFIELD_WERROR "Treat compiler warnings as errors" OFF)
option(GOMPEIFIELD_SANITIZE "Build with AddressSanitizer and UBSan (GCC/Clang)" OFF)
option(GOMPEIFIELD_TLS "Serve the control API over HTTPS (OpenSSL, decision D2)" ON)

include(CTest)
include(cmake/CompilerWarnings.cmake)
include(cmake/EmbedFile.cmake)
include(cmake/Dependencies.cmake)

set(
  GOMPEIFIELD_PYTHON
  AUTO
  CACHE STRING
  "Python SDK tests and the Python hellofield: ON (required), OFF, or AUTO (when a suitable Python is found; see scripts/setup-python.sh)"
)
set_property(CACHE GOMPEIFIELD_PYTHON PROPERTY STRINGS AUTO ON OFF)

add_subdirectory(common)
add_subdirectory(hub)
add_subdirectory(sdk/cpp)
add_subdirectory(tools/hellofield)
add_subdirectory(tools/groundtruth)
add_subdirectory(tools/fieldradio)
if(NOT GOMPEIFIELD_PYTHON STREQUAL "OFF")
  add_subdirectory(sdk/python)
else()
  set(GF_PYTHON_FOUND FALSE CACHE INTERNAL "")
endif()
if(BUILD_TESTING)
  add_subdirectory(tests/contract)
  add_subdirectory(tests/conformance)
endif()
include(cmake/Dashboard.cmake)
add_subdirectory(packaging)
