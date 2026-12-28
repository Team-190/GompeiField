# gompeifield_hub_core: the hub's logic plus small utilities (and gompeifield_common) and the platform
# process layer, kept free of network I/O so it can be unit tested on its own.
# gompeifield_hub_runtime: the running hub (control API, NT4, recorder, mDNS).
# gompeifieldd: the hub executable. gompeifield: the CLI client.

if(WIN32)
  set(_gf_platform_sources src/platform/process_windows.cpp)
else()
  set(_gf_platform_sources src/platform/process_posix.cpp)
endif()

add_library(
  gompeifield_hub_core
  STATIC
  src/manifest/duration.cpp
  src/manifest/manifest.cpp
  src/manifest/toml_to_json.cpp
  src/supervisor/dependency_order.cpp
  src/supervisor/tool_supervisor.cpp
  src/hub/auth.cpp
  src/hub/bundle.cpp
  src/hub/bundle_store.cpp
  src/hub/config_store.cpp
  src/hub/hub_config.cpp
  src/hub/log_store.cpp
  src/hub/registry.cpp
  src/util/json_schema.cpp
  src/util/time.cpp
  ${_gf_platform_sources}
)
add_library(gompeifield::hub_core ALIAS gompeifield_hub_core)

target_include_directories(gompeifield_hub_core PUBLIC include)
target_link_libraries(
  gompeifield_hub_core
  PUBLIC gompeifield::common tomlplusplus::tomlplusplus jsoncons
)
find_package(Threads REQUIRED)
target_link_libraries(gompeifield_hub_core PUBLIC Threads::Threads)
target_link_libraries(gompeifield_hub_core PRIVATE miniz)
gf_target_defaults(gompeifield_hub_core)
gf_embed_file(
  gompeifield_hub_core
  manifest_schema
  "${PROJECT_SOURCE_DIR}/schemas/manifest.schema.json"
)
gf_embed_file(
  gompeifield_hub_core
  field_config_schema
  "${PROJECT_SOURCE_DIR}/schemas/field-config.schema.json"
)

configure_file(
  src/version.hpp.in
  "${CMAKE_CURRENT_BINARY_DIR}/generated/gompeifield/version.hpp"
  @ONLY
)
target_include_directories(gompeifield_hub_core PUBLIC "${CMAKE_CURRENT_BINARY_DIR}/generated")

if(GOMPEIFIELD_TLS)
  add_library(gompeifield_hub_tls STATIC src/tls/certificate.cpp)
  add_library(gompeifield::hub_tls ALIAS gompeifield_hub_tls)
  target_link_libraries(
    gompeifield_hub_tls
    PUBLIC gompeifield::hub_core OpenSSL::SSL OpenSSL::Crypto
  )
  target_compile_definitions(gompeifield_hub_tls PUBLIC GOMPEIFIELD_HAS_TLS=1)
  gf_target_defaults(gompeifield_hub_tls)
endif()

add_library(gompeifield_hub_runtime STATIC src/hub/api.cpp src/hub/hub.cpp src/hub/nt_bridge.cpp)
add_library(gompeifield::hub_runtime ALIAS gompeifield_hub_runtime)
target_link_libraries(
  gompeifield_hub_runtime
  PUBLIC gompeifield::hub_core
  PRIVATE httplib::httplib wpilib::ntcore
)
if(GOMPEIFIELD_TLS)
  target_link_libraries(gompeifield_hub_runtime PUBLIC gompeifield::hub_tls)
endif()
gf_target_defaults(gompeifield_hub_runtime)

add_executable(gompeifieldd src/main.cpp)
target_link_libraries(gompeifieldd PRIVATE gompeifield::hub_runtime)
gf_target_defaults(gompeifieldd)
gf_copy_runtime_libs(gompeifieldd)

# gompeifield: the command-line client for the control API.
add_executable(gompeifield_cli src/cli/main.cpp)
set_target_properties(gompeifield_cli PROPERTIES OUTPUT_NAME gompeifield)
target_link_libraries(gompeifield_cli PRIVATE gompeifield::hub_core httplib::httplib)
if(GOMPEIFIELD_TLS)
  target_link_libraries(gompeifield_cli PRIVATE OpenSSL::SSL OpenSSL::Crypto)
endif()
gf_target_defaults(gompeifield_cli)
gf_copy_runtime_libs(gompeifield_cli)

if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
