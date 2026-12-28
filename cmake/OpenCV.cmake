# Prebuilt OpenCV shared libraries from WPILib's Maven, pinned by version and
# SHA-256 in versions.json (opencv). Creates an imported target for each
# module below, e.g. opencv::calib3d. To use another module, add it to the
# list and give its dependencies.
#
# Kept apart from GF_WPILIB_RUNTIME_FILES: the hub doesn't use OpenCV, so its
# package doesn't ship it. gf_copy_opencv_libs(<target>) copies the DLLs next
# to an executable on Windows; on Linux the build RPATH finds the .so files.
# Uses the platform settings from WPILib.cmake.

string(JSON _gf_cv_version GET "${_gf_versions}" opencv version)
string(JSON _gf_cv_url GET "${_gf_versions}" opencv base_url)

foreach(_kind headers ${_gf_wpi_classifier})
  string(JSON _sha GET "${_gf_versions}" opencv sha256 "${_kind}")
  FetchContent_Declare(
    opencv_${_kind}
    URL "${_gf_cv_url}/${_gf_cv_version}/opencv-cpp-${_gf_cv_version}-${_kind}.zip"
    URL_HASH SHA256=${_sha}
    DOWNLOAD_EXTRACT_TIMESTAMP ON
  )
  FetchContent_MakeAvailable(opencv_${_kind})
endforeach()
set(_headers "${opencv_headers_SOURCE_DIR}")
set(_libdir "${opencv_${_gf_wpi_classifier}_SOURCE_DIR}/${_gf_wpi_os}/x86-64/shared")

# 4.10.0-3 -> opencv_core4100.dll and libopencv_core.so.4.10
if(NOT _gf_cv_version MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)")
  message(FATAL_ERROR "versions.json opencv.version: can't read ${_gf_cv_version}")
endif()
set(_gf_cv_digits "${CMAKE_MATCH_1}${CMAKE_MATCH_2}${CMAKE_MATCH_3}")
set(_gf_cv_soversion "${CMAKE_MATCH_1}.${CMAKE_MATCH_2}")

# Each module's direct dependencies.
set(_gf_cv_deps_core "")
set(_gf_cv_deps_imgproc core)
set(_gf_cv_deps_imgcodecs imgproc)
set(_gf_cv_deps_flann core)
set(_gf_cv_deps_features2d flann imgproc)
set(_gf_cv_deps_calib3d features2d)
set(_gf_cv_deps_dnn imgproc)
set(_gf_cv_deps_objdetect calib3d dnn)

set(GF_OPENCV_RUNTIME_FILES "")
foreach(
  _module
  core
  imgproc
  imgcodecs
  flann
  features2d
  calib3d
  dnn
  objdetect
)
  add_library(opencv::${_module} SHARED IMPORTED GLOBAL)
  if(WIN32)
    set(_base "${_libdir}/opencv_${_module}${_gf_cv_digits}${_gf_wpi_suffix}")
    set(_runtime "${_base}.dll")
    set_target_properties(opencv::${_module} PROPERTIES IMPORTED_IMPLIB "${_base}.lib")
  else()
    set(_runtime "${_libdir}/libopencv_${_module}.so.${_gf_cv_soversion}")
  endif()
  if(NOT EXISTS "${_runtime}")
    message(
      FATAL_ERROR
      "OpenCV ${_module}: expected ${_runtime} in the ${_gf_wpi_classifier} artifact"
    )
  endif()
  list(TRANSFORM _gf_cv_deps_${_module} PREPEND "opencv::" OUTPUT_VARIABLE _deps)
  set_target_properties(
    opencv::${_module}
    PROPERTIES
      IMPORTED_LOCATION "${_runtime}"
      INTERFACE_INCLUDE_DIRECTORIES "${_headers}"
      INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${_headers}"
      INTERFACE_LINK_LIBRARIES "${_deps}"
  )
  list(APPEND GF_OPENCV_RUNTIME_FILES "${_runtime}")
endforeach()
set(GF_OPENCV_RUNTIME_FILES "${GF_OPENCV_RUNTIME_FILES}" CACHE INTERNAL "OpenCV shared libraries")

function(gf_copy_opencv_libs target)
  if(WIN32)
    add_custom_command(
      TARGET ${target}
      POST_BUILD
      COMMAND
        ${CMAKE_COMMAND} -E copy_if_different ${GF_OPENCV_RUNTIME_FILES}
        "$<TARGET_FILE_DIR:${target}>"
      COMMAND_EXPAND_LISTS
      VERBATIM
    )
  endif()
endfunction()
