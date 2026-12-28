# Install rules and CPack packages (Stage 0, milestone 5). Two packages on each
# OS, so a field laptop can take the dashboard without a hub service:
#
#   hub        gompeifieldd (as a service), the gompeifield CLI, WPILib and
#              OpenSSL libraries, the first-party tools (C++ hellofield), the
#              Python tool runtime (python-runtime.cmake), and the Python
#              hellofield as a bundle to try `gompeifield tool install` with
#   dashboard  the Flutter app (GOMPEIFIELD_PACKAGE_DASHBOARD=ON)
#
#   Linux:   cpack -G DEB          -> gompeifield-hub_*.deb, gompeifield-dashboard_*.deb
#   Windows: cpack -G WIX -D GF_PACKAGE=hub        -> gompeifield-hub-*.msi
#            cpack -G WIX -D GF_PACKAGE=dashboard  -> gompeifield-dashboard-*.msi
#
# The linux-package and windows-msvc-package presets set everything up.
# Installing (cpack included) downloads the Python tool runtime's wheels, and
# on Windows Python itself, as versions.json (hub_python) pins them.
#
# Layout (Linux, prefix /usr)          Windows (C:\Program Files\GompeiField)
#   /usr/bin/gompeifieldd, gompeifield   bin\gompeifieldd.exe, gompeifield.exe, DLLs
#   /usr/lib/gompeifield/lib/*.so        (in bin\)
#   /usr/lib/gompeifield/tools/<tool>/   tools\<tool>\
#   /usr/lib/gompeifield/python/         python\ (python.exe; packages in Lib\site-packages)
#   /usr/lib/gompeifield/bundles/        bundles\ (example .gftool files)
#   /etc/gompeifield/gompeifieldd.toml   etc\gompeifieldd.toml
#   /var/lib/gompeifield (data)          %ProgramData%\GompeiField (data)
#   /usr/lib/gompeifield/dashboard/      dashboard\

option(
  GOMPEIFIELD_PACKAGE_DASHBOARD
  "Build the dashboard with flutter as part of the build, and package it"
  OFF
)
set(
  GOMPEIFIELD_PACKAGE_MAINTAINER
  "Team 190 <gompeifield@example.invalid>"
  CACHE STRING
  "Debian Maintainer field (name <email>)"
)

if(WIN32)
  set(GF_INSTALL_BIN bin)
  set(GF_INSTALL_LIBS bin)
  set(GF_INSTALL_TOOLS tools)
  set(GF_INSTALL_DASHBOARD dashboard)
  set(GF_INSTALL_BUNDLES bundles)
  set(GF_INSTALL_PYTHON_HOME python)
  set(GF_INSTALL_PYTHON_SITE python/Lib/site-packages)
else()
  set(GF_INSTALL_BIN bin)
  set(GF_INSTALL_LIBS lib/gompeifield/lib)
  set(GF_INSTALL_TOOLS lib/gompeifield/tools)
  set(GF_INSTALL_DASHBOARD lib/gompeifield/dashboard)
  set(GF_INSTALL_BUNDLES lib/gompeifield/bundles)
  set(GF_INSTALL_PYTHON_SITE lib/gompeifield/python)
  # Installed binaries find the private WPILib copies by RPATH, not the
  # system library path.
  set_target_properties(
    gompeifieldd
    gompeifield_cli
    PROPERTIES INSTALL_RPATH "\$ORIGIN/../lib/gompeifield/lib"
  )
  set_target_properties(hellofield_cpp PROPERTIES INSTALL_RPATH "\$ORIGIN/../../../lib")
endif()

# --- hub --------------------------------------------------------------------

install(TARGETS gompeifieldd gompeifield_cli RUNTIME DESTINATION ${GF_INSTALL_BIN} COMPONENT hub)
install(FILES ${GF_WPILIB_RUNTIME_FILES} DESTINATION ${GF_INSTALL_LIBS} COMPONENT hub)
if(NOT WIN32 AND CMAKE_STRIP)
  # WPILib's Linux libraries come with debug info (about 110 MB of it);
  # CPACK_STRIP_FILES only strips our own targets.
  set(_gf_libnames "")
  foreach(_lib IN LISTS GF_WPILIB_RUNTIME_FILES)
    get_filename_component(_name "${_lib}" NAME)
    list(APPEND _gf_libnames "${_name}")
  endforeach()
  install(
    CODE
      "
    foreach(_lib ${_gf_libnames})
      execute_process(COMMAND \"${CMAKE_STRIP}\" --strip-unneeded
        \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${GF_INSTALL_LIBS}/\${_lib}\" COMMAND_ERROR_IS_FATAL ANY)
    endforeach()"
    COMPONENT hub
  )
endif()

install(TARGETS hellofield_cpp RUNTIME DESTINATION ${GF_INSTALL_TOOLS}/hellofield/bin COMPONENT hub)
install(FILES ${GF_HELLOFIELD_FILES} DESTINATION ${GF_INSTALL_TOOLS}/hellofield COMPONENT hub)

if(WIN32)
  # Each tool runs from its own bin\, so it carries its own DLLs.
  install(
    FILES ${GF_WPILIB_RUNTIME_FILES}
    DESTINATION ${GF_INSTALL_TOOLS}/hellofield/bin
    COMPONENT hub
  )
  install(FILES windows/gompeifieldd.toml DESTINATION etc COMPONENT hub)
  # The MSVC runtime, app-local, so no separate redistributable is needed.
  set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP TRUE)
  include(InstallRequiredSystemLibraries)
  install(PROGRAMS ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS} DESTINATION ${GF_INSTALL_BIN} COMPONENT hub)
  install(
    PROGRAMS ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS}
    DESTINATION ${GF_INSTALL_TOOLS}/hellofield/bin
    COMPONENT hub
  )
else()
  # The hub reads /etc/gompeifield/gompeifieldd.toml (hub/src/system_paths.hpp),
  # whatever the prefix.
  install(FILES linux/gompeifieldd.toml DESTINATION /etc/gompeifield COMPONENT hub)
  install(FILES linux/gompeifieldd.service DESTINATION lib/systemd/system COMPONENT hub)
endif()

# --- Python tool runtime -----------------------------------------------------

string(JSON _gf_py_version GET "${_gf_versions}" hub_python version)
string(JSON _gf_py_glibc GET "${_gf_versions}" hub_python linux_glibc)
string(JSON _gf_py_embed_url GET "${_gf_versions}" hub_python windows_embed url)
string(JSON _gf_py_embed_sha GET "${_gf_versions}" hub_python windows_embed sha256)
string(JSON _gf_py_websockets GET "${_gf_versions}" python_deps websockets)
set(_gf_py_requirements "pyntcore==${GF_WPILIB_VERSION}" "websockets~=${_gf_py_websockets}.0")
install(
  CODE
    "
  set(GF_PY_TARGET \"$<IF:$<BOOL:${WIN32}>,windows,linux>\")
  set(GF_PY_BUILD_PYTHON \"${GF_PYTHON_EXECUTABLE}\")
  set(GF_PY_VERSION \"${_gf_py_version}\")
  set(GF_PY_GLIBC \"${_gf_py_glibc}\")
  set(GF_PY_REQUIREMENTS \"${_gf_py_requirements}\")
  set(GF_PY_SDK_SRC \"${PROJECT_SOURCE_DIR}/sdk/python/src\")
  set(GF_PY_SITE \"${GF_INSTALL_PYTHON_SITE}\")
  set(GF_PY_HOME \"${GF_INSTALL_PYTHON_HOME}\")
  set(GF_PY_EMBED_URL \"${_gf_py_embed_url}\")
  set(GF_PY_EMBED_SHA256 \"${_gf_py_embed_sha}\")
  set(GF_PY_CACHE \"${CMAKE_BINARY_DIR}/_python-runtime\")"
  COMPONENT hub
)
install(SCRIPT python-runtime.cmake COMPONENT hub)
if(GF_HELLOFIELD_PYTHON_BUNDLE)
  install(FILES "${GF_HELLOFIELD_PYTHON_BUNDLE}" DESTINATION ${GF_INSTALL_BUNDLES} COMPONENT hub)
endif()

# --- dashboard --------------------------------------------------------------

if(GOMPEIFIELD_PACKAGE_DASHBOARD)
  find_program(GF_FLUTTER flutter)
  if(NOT GF_FLUTTER)
    message(
      FATAL_ERROR
      "GOMPEIFIELD_PACKAGE_DASHBOARD=ON needs flutter on PATH (versions.json toolchain.flutter)"
    )
  endif()
  set(_gf_dash_src "${PROJECT_SOURCE_DIR}/dashboard")
  if(WIN32)
    set(_gf_dash_platform windows)
    set(_gf_dash_bundle "${_gf_dash_src}/build/windows/x64/runner/Release")
  else()
    set(_gf_dash_platform linux)
    set(_gf_dash_bundle "${_gf_dash_src}/build/linux/x64/release/bundle")
  endif()
  add_custom_target(
    dashboard_bundle
    ALL
    COMMAND "${GF_FLUTTER}" build ${_gf_dash_platform} --release
    WORKING_DIRECTORY "${_gf_dash_src}"
    COMMENT "flutter build ${_gf_dash_platform} --release"
    USES_TERMINAL
    VERBATIM
  )

  install(
    DIRECTORY "${_gf_dash_bundle}/"
    DESTINATION ${GF_INSTALL_DASHBOARD}
    USE_SOURCE_PERMISSIONS
    COMPONENT dashboard
  )
  if(WIN32)
    install(
      PROGRAMS ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS}
      DESTINATION ${GF_INSTALL_DASHBOARD}
      COMPONENT dashboard
    )
  else()
    install(PROGRAMS linux/gompeifield-dashboard DESTINATION bin COMPONENT dashboard)
    install(
      FILES linux/org.team190.gompeifield_dashboard.desktop
      DESTINATION share/applications
      COMPONENT dashboard
    )
    install(
      FILES assets/gompeifield-dashboard.svg
      DESTINATION share/icons/hicolor/scalable/apps
      COMPONENT dashboard
    )
  endif()
  set(CPACK_COMPONENTS_ALL hub dashboard)
else()
  set(CPACK_COMPONENTS_ALL hub)
endif()

# --- CPack ------------------------------------------------------------------

set(CPACK_PACKAGE_NAME gompeifield)
set(CPACK_PACKAGE_VENDOR "FRC Team 190")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "GompeiField: FRC field toolsuite")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/Team-190/GompeiField")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "GompeiField")
set(CPACK_PACKAGE_CHECKSUM SHA256)
set(CPACK_STRIP_FILES ON)

set(CPACK_COMPONENT_HUB_DISPLAY_NAME "Hub")
set(
  CPACK_COMPONENT_HUB_DESCRIPTION
  "The GompeiField hub service, the gompeifield command-line client, and the first-party tools."
)
set(CPACK_COMPONENT_DASHBOARD_DISPLAY_NAME "Dashboard")
set(CPACK_COMPONENT_DASHBOARD_DESCRIPTION "The GompeiField dashboard app, for field laptops.")

# Debian: one .deb per component.
set(CPACK_DEB_COMPONENT_INSTALL ON)
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_DEBIAN_PACKAGE_MAINTAINER "${GOMPEIFIELD_PACKAGE_MAINTAINER}")
set(CPACK_DEBIAN_PACKAGE_SECTION net)
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_CONTROL_STRICT_PERMISSION TRUE)
set(CPACK_DEBIAN_HUB_PACKAGE_NAME gompeifield-hub)
# CPack puts CPACK_PACKAGE_DESCRIPTION_SUMMARY first, as the synopsis.
set(
  CPACK_DEBIAN_HUB_DESCRIPTION
  "The hub: runs and supervises GompeiField tools as a systemd service\n(gompeifieldd), serves the control API (HTTPS, port 5800) and an NT4\nserver (port 5810). Includes the gompeifield command-line client, the\nPython tool runtime, and the hellofield example tool."
)
# python3: the runtime for Python tools, at the minor version the packaged
# wheels are built for (versions.json hub_python.version).
set(
  CPACK_DEBIAN_HUB_PACKAGE_DEPENDS
  "passwd, systemd, python3 (>= ${_gf_py_version}), python3 (<< ${_gf_py_version}.999)"
)
# ntcore announces the hub over mDNS through Avahi when it's there.
set(CPACK_DEBIAN_HUB_PACKAGE_RECOMMENDS "avahi-daemon, libavahi-client3")
set(
  CPACK_DEBIAN_HUB_PACKAGE_CONTROL_EXTRA
  "${CMAKE_CURRENT_SOURCE_DIR}/linux/debian-hub/postinst"
  "${CMAKE_CURRENT_SOURCE_DIR}/linux/debian-hub/prerm"
  "${CMAKE_CURRENT_SOURCE_DIR}/linux/debian-hub/postrm"
  "${CMAKE_CURRENT_SOURCE_DIR}/linux/debian-hub/conffiles"
)
set(CPACK_DEBIAN_DASHBOARD_PACKAGE_NAME gompeifield-dashboard)
set(
  CPACK_DEBIAN_DASHBOARD_DESCRIPTION
  "The dashboard: the desktop app for a GompeiField hub, showing its tools,\ntheir panels, logs and config, and the shared field config."
)
# Flutter reaches EGL, GLES and GL through libepoxy, which opens them with
# dlopen, so dpkg-shlibdeps can't see them. Mesa provides the drivers
# (software rendering where there's no GPU driver).
set(CPACK_DEBIAN_DASHBOARD_PACKAGE_DEPENDS "libegl1, libgles2, libgl1")
set(CPACK_DEBIAN_DASHBOARD_PACKAGE_RECOMMENDS "libegl-mesa0, libgl1-mesa-dri")
set(
  CPACK_DEBIAN_DASHBOARD_PACKAGE_CONTROL_EXTRA
  "${CMAKE_CURRENT_SOURCE_DIR}/linux/debian-dashboard/postinst"
  "${CMAKE_CURRENT_SOURCE_DIR}/linux/debian-dashboard/postrm"
)

# Windows: WiX v4. The project config file picks the hub or the dashboard
# (cpack -D GF_PACKAGE=...), since each is its own MSI.
set(CPACK_WIX_VERSION 4)
set(CPACK_WIX_ARCHITECTURE x64)
set(CPACK_WIX_PROGRAM_MENU_FOLDER "GompeiField")
set(GF_WIX_HUB_UPGRADE_GUID "201B9F1A-62A5-44E7-ABE0-97648D00B729")
set(GF_WIX_DASHBOARD_UPGRADE_GUID "82354DDF-0690-41AC-BFF6-762FD35C96B2")
set(GF_WIX_HUB_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/windows/hub-patch.xml")
configure_file(
  CPackProjectConfig.cmake.in
  "${CMAKE_CURRENT_BINARY_DIR}/CPackProjectConfig.cmake"
  @ONLY
)
set(CPACK_PROJECT_CONFIG_FILE "${CMAKE_CURRENT_BINARY_DIR}/CPackProjectConfig.cmake")

include(CPack)
