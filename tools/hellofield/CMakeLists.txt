# hellofield, built into ready-to-install tool directories:
#   <build>/tools/cpp/hellofield/      the C++ build (bin/hellofield)
#   <build>/tools/python/hellofield/   the Python one (sdk/python/CMakeLists.txt)
# The Python one runs on the hub's Python (run.runtime = "python"); its
# manifest is this one with the entrypoints swapped for the script.

set(
  GF_HELLOFIELD_FILES
  "${CMAKE_CURRENT_SOURCE_DIR}/gompeifield-tool.toml"
  "${CMAKE_CURRENT_SOURCE_DIR}/config.schema.json"
  "${CMAKE_CURRENT_SOURCE_DIR}/config.default.json"
  CACHE INTERNAL
  "hellofield files every build of it installs"
)

set(_gf_dir "${CMAKE_BINARY_DIR}/tools/cpp/hellofield")
add_executable(hellofield_cpp cpp/main.cpp)
target_link_libraries(hellofield_cpp PRIVATE gompeifield::sdk)
gf_target_defaults(hellofield_cpp)
set_target_properties(
  hellofield_cpp
  PROPERTIES
    OUTPUT_NAME hellofield
    RUNTIME_OUTPUT_DIRECTORY "${_gf_dir}/bin"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${_gf_dir}/bin"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${_gf_dir}/bin"
)
gf_copy_runtime_libs(hellofield_cpp)
# Runs on every build (copy_if_different makes it cheap), so a manifest edit
# alone reaches the build tree.
add_custom_target(
  hellofield_cpp_files
  ALL
  COMMAND ${CMAKE_COMMAND} -E make_directory "${_gf_dir}"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${GF_HELLOFIELD_FILES} "${_gf_dir}"
  COMMENT "hellofield (C++) files -> ${_gf_dir}"
  VERBATIM
)
add_dependencies(hellofield_cpp hellofield_cpp_files)
