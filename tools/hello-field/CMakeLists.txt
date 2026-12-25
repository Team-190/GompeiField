# hello-field, built into ready-to-install tool directories:
#   <build>/tools/cpp/hello-field/      the C++ build (bin/hello-field)
#   <build>/tools/python/hello-field/   the Python one (sdk/python/CMakeLists.txt)
# The Python one runs on the hub's Python (run.runtime = "python"); its
# manifest is this one with the entrypoints swapped for the script.

set(GF_HELLO_FIELD_FILES
  "${CMAKE_CURRENT_SOURCE_DIR}/gompeifield-tool.toml"
  "${CMAKE_CURRENT_SOURCE_DIR}/config.schema.json"
  "${CMAKE_CURRENT_SOURCE_DIR}/config.default.json"
  CACHE INTERNAL "hello-field files every build of it installs")

set(_gf_dir "${CMAKE_BINARY_DIR}/tools/cpp/hello-field")
add_executable(hello_field_cpp cpp/main.cpp)
target_link_libraries(hello_field_cpp PRIVATE gompeifield::sdk)
gf_target_defaults(hello_field_cpp)
set_target_properties(hello_field_cpp PROPERTIES
  OUTPUT_NAME hello-field
  RUNTIME_OUTPUT_DIRECTORY "${_gf_dir}/bin"
  RUNTIME_OUTPUT_DIRECTORY_DEBUG "${_gf_dir}/bin"
  RUNTIME_OUTPUT_DIRECTORY_RELEASE "${_gf_dir}/bin")
gf_copy_runtime_libs(hello_field_cpp)
# Runs on every build (copy_if_different makes it cheap), so a manifest edit
# alone reaches the build tree.
add_custom_target(hello_field_cpp_files ALL
  COMMAND ${CMAKE_COMMAND} -E make_directory "${_gf_dir}"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different ${GF_HELLO_FIELD_FILES} "${_gf_dir}"
  COMMENT "hello-field (C++) files -> ${_gf_dir}"
  VERBATIM)
add_dependencies(hello_field_cpp hello_field_cpp_files)
