# gompeifield-sdk-python: its pytest suite, and the Python build of
# hello-field at <build>/tools/python/hello-field/.
#
# Needs a Python with the SDK's dependencies (pyntcore, websockets, pytest):
# scripts/setup-python.sh or scripts/setup-python.ps1 makes one in .venv/,
# which is used by default. GF_PYTHON picks another.

set(GF_PYTHON "" CACHE FILEPATH "Python for the SDK tests (default: <source>/.venv)")
if(NOT GF_PYTHON)
  if(EXISTS "${PROJECT_SOURCE_DIR}/.venv/bin/python")
    set(_gf_python "${PROJECT_SOURCE_DIR}/.venv/bin/python")
  elseif(EXISTS "${PROJECT_SOURCE_DIR}/.venv/Scripts/python.exe")
    set(_gf_python "${PROJECT_SOURCE_DIR}/.venv/Scripts/python.exe")
  else()
    find_package(Python3 ${GF_PYTHON_MIN} COMPONENTS Interpreter QUIET)
    set(_gf_python "${Python3_EXECUTABLE}")
  endif()
else()
  set(_gf_python "${GF_PYTHON}")
endif()

set(_gf_python_ok FALSE)
if(_gf_python)
  execute_process(
    COMMAND "${_gf_python}" -c "import sys, ntcore, websockets, pytest; sys.exit(0 if sys.version_info >= tuple(int(p) for p in '${GF_PYTHON_MIN}'.split('.')) else 1)"
    RESULT_VARIABLE _gf_python_result OUTPUT_QUIET ERROR_QUIET)
  if(_gf_python_result EQUAL 0)
    set(_gf_python_ok TRUE)
  endif()
endif()

if(NOT _gf_python_ok)
  set(_gf_python_msg "No Python >= ${GF_PYTHON_MIN} with pyntcore, websockets and pytest (tried '${_gf_python}'). Run scripts/setup-python.sh (or .ps1), or set GF_PYTHON.")
  if(GOMPEIFIELD_PYTHON STREQUAL "ON")
    message(FATAL_ERROR "${_gf_python_msg}")
  endif()
  message(WARNING "${_gf_python_msg} Skipping the Python SDK tests and the Python hello-field.")
  set(GF_PYTHON_FOUND FALSE CACHE INTERNAL "")
  return()
endif()
message(STATUS "Python SDK: ${_gf_python}")
set(GF_PYTHON_FOUND TRUE CACHE INTERNAL "")
set(GF_PYTHON_EXECUTABLE "${_gf_python}" CACHE INTERNAL "")

if(BUILD_TESTING)
  add_test(NAME python-sdk
    COMMAND "${_gf_python}" -m pytest -q -p no:cacheprovider -W error::DeprecationWarning
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
  set_tests_properties(python-sdk PROPERTIES
    LABELS sdk TIMEOUT 300
    ENVIRONMENT "PYTHONPATH=${CMAKE_CURRENT_SOURCE_DIR}/src")
endif()

# hello-field, Python build: <build>/tools/python/hello-field/, a tool folder
# for the hub's own Python (run.runtime = "python"; the hub needs --python and
# --python-path, or python and python_path in its config), and the same
# folder packed as <build>/tools/bundles/hello-field-<version>-python.gftool.
# Its manifest is the shared one with the [run] entrypoints swapped for the
# script, so the two builds can't drift apart.
set(_gf_dir "${CMAKE_BINARY_DIR}/tools/python/hello-field")
set(_gf_manifest "${PROJECT_SOURCE_DIR}/tools/hello-field/gompeifield-tool.toml")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_gf_manifest}")
file(READ "${_gf_manifest}" _gf_toml)
set(_gf_native [=[platforms   = ["linux-x86_64", "windows-x86_64"]
entrypoint.linux-x86_64   = "bin/hello-field"
entrypoint.windows-x86_64 = "bin/hello-field.exe"]=])
set(_gf_script [=[runtime     = "python"
platforms   = ["linux-x86_64", "windows-x86_64"]
entrypoint.linux-x86_64   = "hello_field.py"
entrypoint.windows-x86_64 = "hello_field.py"]=])
string(FIND "${_gf_toml}" "${_gf_native}" _gf_at)
if(_gf_at EQUAL -1)
  message(FATAL_ERROR "tools/hello-field/gompeifield-tool.toml: its [run] platforms and "
    "entrypoints changed; update sdk/python/CMakeLists.txt to match")
endif()
string(REPLACE "${_gf_native}" "${_gf_script}" _gf_toml "${_gf_toml}")
string(REGEX MATCH "\nversion +=[ ]*\"([^\"]+)\"" _gf_unused "${_gf_toml}")
set(GF_HELLO_FIELD_VERSION "${CMAKE_MATCH_1}" CACHE INTERNAL "hello-field's version")
file(CONFIGURE OUTPUT "${_gf_dir}/gompeifield-tool.toml"
  CONTENT "# Generated from tools/hello-field/gompeifield-tool.toml for the Python build.\n\n${_gf_toml}"
  @ONLY)
set(_gf_files ${GF_HELLO_FIELD_FILES})
list(FILTER _gf_files EXCLUDE REGEX "gompeifield-tool\\.toml$")
add_custom_target(hello_field_python ALL
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${_gf_files}
          "${PROJECT_SOURCE_DIR}/tools/hello-field/python/hello_field.py" "${_gf_dir}"
  COMMENT "hello-field (Python) -> ${_gf_dir}"
  VERBATIM)
set(GF_HELLO_FIELD_PYTHON_BUNDLE
  "${CMAKE_BINARY_DIR}/tools/bundles/hello-field-${GF_HELLO_FIELD_VERSION}-python.gftool"
  CACHE INTERNAL "the Python hello-field as a .gftool")
add_custom_command(OUTPUT "${GF_HELLO_FIELD_PYTHON_BUNDLE}"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/tools/bundles"
  COMMAND $<TARGET_FILE:gompeifield_cli> tool pack "${_gf_dir}" -o "${GF_HELLO_FIELD_PYTHON_BUNDLE}"
  DEPENDS gompeifield_cli hello_field_python "${_gf_dir}/gompeifield-tool.toml" ${_gf_files}
          "${PROJECT_SOURCE_DIR}/tools/hello-field/python/hello_field.py"
  COMMENT "hello-field (Python) -> ${GF_HELLO_FIELD_PYTHON_BUNDLE}"
  VERBATIM)
add_custom_target(hello_field_python_bundle ALL DEPENDS "${GF_HELLO_FIELD_PYTHON_BUNDLE}")
set(GF_PYTHON_SDK_SRC "${CMAKE_CURRENT_SOURCE_DIR}/src" CACHE INTERNAL "the Python SDK's sources")
