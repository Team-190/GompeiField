# Prebuilt WPILib C++ shared libraries (ntcore, wpinet, wpiutil) from WPILib's
# Maven, pinned by version and SHA-256 in versions.json. Creates imported
# targets wpilib::wpiutil, wpilib::wpinet and wpilib::ntcore, and the
# headers-only wpilib::units (units/length.h and so on).
#
# Windows Debug builds use the "debug" artifacts so the MSVC runtime matches.
# gf_copy_runtime_libs(<target>) copies the DLLs next to an executable on
# Windows; on Linux the build RPATH finds the .so files.

include(FetchContent)

string(JSON GF_WPILIB_VERSION GET "${_gf_versions}" wpilib version)
string(JSON _gf_wpi_maven GET "${_gf_versions}" wpilib base_maven_url)

if(WIN32)
  set(_gf_wpi_os windows)
  if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(_gf_wpi_classifier windowsx86-64debug)
    set(_gf_wpi_suffix d)
  else()
    set(_gf_wpi_classifier windowsx86-64)
    set(_gf_wpi_suffix "")
  endif()
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
  set(_gf_wpi_os linux)
  set(_gf_wpi_classifier linuxx86-64)
  set(_gf_wpi_suffix "")
else()
  message(
    FATAL_ERROR
    "WPILib prebuilt libraries: unsupported platform ${CMAKE_SYSTEM_NAME}/${CMAKE_SYSTEM_PROCESSOR}"
  )
endif()

function(_gf_wpi_fetch component kind)
  set(_key "${component}-${kind}")
  string(JSON _sha GET "${_gf_versions}" wpilib sha256 "${_key}")
  set(_file "${component}-cpp-${GF_WPILIB_VERSION}-${kind}.zip")
  FetchContent_Declare(
    wpilib_${component}_${kind}
    URL "${_gf_wpi_maven}/${component}/${component}-cpp/${GF_WPILIB_VERSION}/${_file}"
    URL_HASH SHA256=${_sha}
    DOWNLOAD_EXTRACT_TIMESTAMP ON
  )
  FetchContent_MakeAvailable(wpilib_${component}_${kind})
  string(TOLOWER "wpilib_${component}_${kind}" _lower)
  set(_gf_wpi_dir "${${_lower}_SOURCE_DIR}" PARENT_SCOPE)
endfunction()

set(GF_WPILIB_RUNTIME_FILES "")
foreach(_component wpiutil wpinet ntcore)
  _gf_wpi_fetch(${_component} headers)
  set(_headers "${_gf_wpi_dir}")
  _gf_wpi_fetch(${_component} ${_gf_wpi_classifier})
  set(_libdir "${_gf_wpi_dir}/${_gf_wpi_os}/x86-64/shared")

  add_library(wpilib::${_component} SHARED IMPORTED GLOBAL)
  set_target_properties(
    wpilib::${_component}
    PROPERTIES
      INTERFACE_INCLUDE_DIRECTORIES "${_headers}"
      INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${_headers}"
  )
  if(WIN32)
    set(_runtime "${_libdir}/${_component}${_gf_wpi_suffix}.dll")
    set_target_properties(
      wpilib::${_component}
      PROPERTIES
        IMPORTED_LOCATION "${_runtime}"
        IMPORTED_IMPLIB "${_libdir}/${_component}${_gf_wpi_suffix}.lib"
    )
  else()
    set(_runtime "${_libdir}/lib${_component}.so")
  endif()
  if(NOT EXISTS "${_runtime}")
    message(
      FATAL_ERROR
      "WPILib ${_component}: expected ${_runtime} in the ${_gf_wpi_classifier} artifact"
    )
  endif()
  if(NOT WIN32)
    # One folder for all three: each finds the others through its RUNPATH
    # ($ORIGIN), which a binary can't help with when the linker leaves out
    # libraries it doesn't call itself (--as-needed, Ubuntu's default).
    set(_staged "${CMAKE_BINARY_DIR}/wpilib/lib")
    file(COPY "${_runtime}" DESTINATION "${_staged}")
    set(_runtime "${_staged}/lib${_component}.so")
    set_target_properties(wpilib::${_component} PROPERTIES IMPORTED_LOCATION "${_runtime}")
  endif()
  list(APPEND GF_WPILIB_RUNTIME_FILES "${_runtime}")
endforeach()

set_property(TARGET wpilib::wpinet PROPERTY INTERFACE_LINK_LIBRARIES wpilib::wpiutil)
set_property(
  TARGET wpilib::ntcore
  PROPERTY INTERFACE_LINK_LIBRARIES "wpilib::wpinet;wpilib::wpiutil"
)
set(GF_WPILIB_RUNTIME_FILES "${GF_WPILIB_RUNTIME_FILES}" CACHE INTERNAL "WPILib shared libraries")

# The units library comes inside wpimath's headers, next to WPILib's own copy of
# Eigen. Only units and gcem (which units needs) are staged, so that copy can't
# get mixed up with ours.
_gf_wpi_fetch(wpimath headers)
set(_staged "${CMAKE_BINARY_DIR}/wpilib/units")
file(
  COPY "${_gf_wpi_dir}/units" "${_gf_wpi_dir}/gcem.hpp" "${_gf_wpi_dir}/gcem_incl"
  DESTINATION "${_staged}"
)
add_library(gf_wpilib_units INTERFACE)
target_include_directories(gf_wpilib_units SYSTEM INTERFACE "${_staged}")
add_library(wpilib::units ALIAS gf_wpilib_units)

# OpenSSL DLLs (Shining Light layout: <root>/bin next to <root>/include).
if(WIN32 AND GOMPEIFIELD_TLS)
  get_filename_component(_gf_ossl_root "${OPENSSL_INCLUDE_DIR}" DIRECTORY)
  file(
    GLOB _gf_ossl_dlls
    "${_gf_ossl_root}/bin/libssl-3*.dll"
    "${_gf_ossl_root}/bin/libcrypto-3*.dll"
  )
  if(NOT _gf_ossl_dlls)
    message(
      WARNING
      "OpenSSL DLLs not found under ${_gf_ossl_root}/bin; put them on PATH to run the hub"
    )
  endif()
  list(APPEND GF_WPILIB_RUNTIME_FILES ${_gf_ossl_dlls})
  set(
    GF_WPILIB_RUNTIME_FILES
    "${GF_WPILIB_RUNTIME_FILES}"
    CACHE INTERNAL
    "Runtime DLLs to copy next to executables"
  )
endif()

function(gf_copy_runtime_libs target)
  if(WIN32)
    add_custom_command(
      TARGET ${target}
      POST_BUILD
      COMMAND
        ${CMAKE_COMMAND} -E copy_if_different ${GF_WPILIB_RUNTIME_FILES}
        "$<TARGET_FILE_DIR:${target}>"
      COMMAND_EXPAND_LISTS
      VERBATIM
    )
  endif()
endfunction()
