# Field Radio (docs/tools/field-radio.md): core/ does the work, app/ connects
# it to the hub. Built into <build>/tools/cpp/fieldradio/, ready to install.

if(NOT GOMPEIFIELD_TLS)
  message(STATUS "Field Radio: skipped, it manages the router over HTTPS (GOMPEIFIELD_TLS)")
  return()
endif()

add_subdirectory(core)

set(_gf_dir "${CMAKE_BINARY_DIR}/tools/cpp/fieldradio")
add_executable(fieldradio app/main.cpp)
target_link_libraries(fieldradio PRIVATE gompeifield::fieldradio_core gompeifield::sdk)
gf_target_defaults(fieldradio)
set_target_properties(
  fieldradio
  PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${_gf_dir}/bin"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${_gf_dir}/bin"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${_gf_dir}/bin"
)
gf_copy_runtime_libs(fieldradio)
add_custom_target(
  fieldradio_files
  ALL
  COMMAND ${CMAKE_COMMAND} -E make_directory "${_gf_dir}"
  COMMAND
    ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/gompeifield-tool.toml"
    "${CMAKE_CURRENT_SOURCE_DIR}/config.schema.json"
    "${CMAKE_CURRENT_SOURCE_DIR}/config.default.json" "${_gf_dir}"
  COMMENT "fieldradio files -> ${_gf_dir}"
  VERBATIM
)
add_dependencies(fieldradio fieldradio_files)
