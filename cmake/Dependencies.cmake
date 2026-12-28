# Third-party C++ libraries, fetched as source archives pinned (URL + SHA-256)
# in versions.json. FetchContent works the same on Ubuntu, Windows and NixOS,
# so no system packages or vcpkg are needed.

include(FetchContent)
set(FETCHCONTENT_QUIET ON)

# toml++: TOML parser for tool manifests (D3).
gf_cpp_dep(tomlplusplus)
FetchContent_Declare(
  tomlplusplus
  URL "${GF_DEP_tomlplusplus_URL}"
  URL_HASH SHA256=${GF_DEP_tomlplusplus_SHA256}
  DOWNLOAD_EXTRACT_TIMESTAMP ON
  SYSTEM
)

# eigen: linear algebra library for ground truth
gf_cpp_dep(eigen)
FetchContent_Declare(
  eigen
  URL "${GF_DEP_eigen_URL}"
  URL_HASH SHA256=${GF_DEP_eigen_SHA256}
  DOWNLOAD_EXTRACT_TIMESTAMP ON
  SYSTEM
)

# jsoncons: JSON plus JSON Schema 2020-12 validation.
gf_cpp_dep(jsoncons)
set(JSONCONS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
  jsoncons
  URL "${GF_DEP_jsoncons_URL}"
  URL_HASH SHA256=${GF_DEP_jsoncons_SHA256}
  DOWNLOAD_EXTRACT_TIMESTAMP ON
  SYSTEM
)

# cpp-httplib: HTTP + WebSocket server and client for the control API (D2).
# HTTPS through OpenSSL when GOMPEIFIELD_TLS is on (the default).
gf_cpp_dep(httplib)
if(GOMPEIFIELD_TLS)
  string(JSON _gf_openssl_min GET "${_gf_versions}" toolchain openssl_min)
  find_package(OpenSSL ${_gf_openssl_min} REQUIRED)
  set(HTTPLIB_REQUIRE_OPENSSL ON CACHE BOOL "" FORCE)
  set(HTTPLIB_USE_OPENSSL_IF_AVAILABLE ON CACHE BOOL "" FORCE)
else()
  set(HTTPLIB_REQUIRE_OPENSSL OFF CACHE BOOL "" FORCE)
  set(HTTPLIB_USE_OPENSSL_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
endif()
set(HTTPLIB_USE_ZLIB_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
set(HTTPLIB_USE_BROTLI_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
set(HTTPLIB_USE_ZSTD_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
set(HTTPLIB_USE_NON_BLOCKING_GETADDRINFO OFF CACHE BOOL "" FORCE)
set(HTTPLIB_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
  httplib
  URL "${GF_DEP_httplib_URL}"
  URL_HASH SHA256=${GF_DEP_httplib_SHA256}
  DOWNLOAD_EXTRACT_TIMESTAMP ON
  SYSTEM
)

# miniz: zip reading and writing for .gftool tool bundles.
gf_cpp_dep(miniz)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_FUZZERS OFF CACHE BOOL "" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(INSTALL_PROJECT OFF CACHE BOOL "" FORCE)
set(AMALGAMATE_SOURCES OFF CACHE BOOL "" FORCE)
set(BUILD_HEADER_ONLY OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
  miniz
  URL "${GF_DEP_miniz_URL}"
  URL_HASH SHA256=${GF_DEP_miniz_SHA256}
  DOWNLOAD_EXTRACT_TIMESTAMP ON
  SYSTEM
)

if(BUILD_TESTING)
  gf_cpp_dep(googletest)
  set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
  set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
  # Match the hub's dynamic MSVC runtime.
  set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
  FetchContent_Declare(
    googletest
    URL "${GF_DEP_googletest_URL}"
    URL_HASH SHA256=${GF_DEP_googletest_SHA256}
    DOWNLOAD_EXTRACT_TIMESTAMP ON
    SYSTEM
  )
  FetchContent_MakeAvailable(googletest)
  include(GoogleTest)
endif()

FetchContent_MakeAvailable(
  tomlplusplus
  eigen
  jsoncons
  httplib
  miniz
)
if(TARGET miniz)
  set_target_properties(miniz PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()

include(${CMAKE_CURRENT_LIST_DIR}/WPILib.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/OpenCV.cmake)
