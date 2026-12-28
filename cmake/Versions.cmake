# Reads versions.json (the single source of truth for versions) and exposes
# what the build needs as GF_* variables. Fails early if the toolchain is older
# than the minimums pinned there.

set(GF_VERSIONS_FILE "${CMAKE_SOURCE_DIR}/versions.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${GF_VERSIONS_FILE}")
file(READ "${GF_VERSIONS_FILE}" _gf_versions)

string(JSON GF_CMAKE_MIN GET "${_gf_versions}" toolchain cmake_min)
string(JSON GF_CXX_STANDARD GET "${_gf_versions}" toolchain cxx_standard)
string(JSON GF_GCC_MIN GET "${_gf_versions}" toolchain gcc_min)
string(JSON GF_MSVC_MIN GET "${_gf_versions}" toolchain msvc_min)
string(JSON GF_PYTHON_MIN GET "${_gf_versions}" toolchain python)

if(CMAKE_VERSION VERSION_LESS GF_CMAKE_MIN)
  message(FATAL_ERROR "CMake ${GF_CMAKE_MIN}+ required (versions.json), found ${CMAKE_VERSION}")
endif()

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS GF_GCC_MIN)
  message(
    FATAL_ERROR
    "GCC ${GF_GCC_MIN}+ required (versions.json), found ${CMAKE_CXX_COMPILER_VERSION}"
  )
endif()
if(MSVC AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS GF_MSVC_MIN)
  message(
    FATAL_ERROR
    "MSVC ${GF_MSVC_MIN}+ required (versions.json), found ${CMAKE_CXX_COMPILER_VERSION}"
  )
endif()

# gf_cpp_dep(<name>) sets GF_DEP_<name>_URL, _SHA256 and _VERSION.
function(gf_cpp_dep name)
  string(JSON _url GET "${_gf_versions}" cpp_deps ${name} url)
  string(JSON _sha GET "${_gf_versions}" cpp_deps ${name} sha256)
  string(JSON _ver GET "${_gf_versions}" cpp_deps ${name} version)
  set(GF_DEP_${name}_URL "${_url}" PARENT_SCOPE)
  set(GF_DEP_${name}_SHA256 "${_sha}" PARENT_SCOPE)
  set(GF_DEP_${name}_VERSION "${_ver}" PARENT_SCOPE)
endfunction()
