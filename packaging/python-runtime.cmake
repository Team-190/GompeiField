# Installs the Python runtime the hub package ships for tools with
# run.runtime = "python": the Python SDK and its dependencies (pyntcore,
# websockets) as wheels for the target Python, plus, on Windows, Python
# itself (python.org's embeddable build). Runs at install time (cmake
# --install, cpack), from packaging/CMakeLists.txt, so ordinary builds never
# download anything.
#
# Set before it runs (install(CODE)):
#   GF_PY_TARGET        linux | windows
#   GF_PY_BUILD_PYTHON  a Python with pip, to fetch the wheels
#   GF_PY_VERSION       the target Python's minor version, e.g. 3.14
#   GF_PY_GLIBC         (linux) the newest glibc the wheels may need, e.g. 2.43
#   GF_PY_REQUIREMENTS  pip requirements (a list)
#   GF_PY_SDK_SRC       sdk/python/src
#   GF_PY_SITE          where the packages go, relative to the prefix
#   GF_PY_HOME          (windows) where Python goes, relative to the prefix
#   GF_PY_EMBED_URL, GF_PY_EMBED_SHA256  (windows) the embeddable zip
#   GF_PY_CACHE         a build-tree folder for downloads

set(_root "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}")
if(NOT IS_ABSOLUTE "${_root}")
  set(_root "${CMAKE_INSTALL_PREFIX}")
endif()
set(_site "${_root}/${GF_PY_SITE}")
string(REPLACE "." "" _abi "cp${GF_PY_VERSION}")

if(NOT GF_PY_BUILD_PYTHON)
  message(
    FATAL_ERROR
    "packaging the hub needs a Python with pip to fetch the Python tool runtime "
    "(scripts/setup-python.sh, or GF_PYTHON)"
  )
endif()

if(GF_PY_TARGET STREQUAL "windows")
  set(_zip "${GF_PY_CACHE}/python-embed.zip")
  file(MAKE_DIRECTORY "${GF_PY_CACHE}")
  set(_have FALSE)
  if(EXISTS "${_zip}")
    file(SHA256 "${_zip}" _sha)
    if(_sha STREQUAL GF_PY_EMBED_SHA256)
      set(_have TRUE)
    endif()
  endif()
  if(NOT _have)
    message(STATUS "Downloading ${GF_PY_EMBED_URL}")
    file(
      DOWNLOAD "${GF_PY_EMBED_URL}"
      "${_zip}"
      EXPECTED_HASH SHA256=${GF_PY_EMBED_SHA256}
      TLS_VERIFY ON
      STATUS _status
    )
    list(GET _status 0 _code)
    if(NOT _code EQUAL 0)
      message(FATAL_ERROR "downloading ${GF_PY_EMBED_URL}: ${_status}")
    endif()
  endif()
  set(_home "${_root}/${GF_PY_HOME}")
  file(REMOVE_RECURSE "${_home}")
  file(ARCHIVE_EXTRACT INPUT "${_zip}" DESTINATION "${_home}")
  # The ._pth file makes Python ignore PYTHONPATH, which the hub sets (for a
  # tool's own lib/ and the SDK). Without it, Python finds its standard library
  # in the zip beside python.exe, as usual.
  file(GLOB _pth "${_home}/*._pth")
  if(_pth)
    file(REMOVE ${_pth})
  endif()
  set(_platforms --platform win_amd64)
else()
  # Every manylinux tag the target's glibc runs: pip takes only the exact tags
  # it's given.
  string(REPLACE "." ";" _glibc "${GF_PY_GLIBC}")
  list(GET _glibc 1 _glibc_minor)
  set(
    _platforms
    --platform
    manylinux1_x86_64
    --platform
    manylinux2010_x86_64
    --platform
    manylinux2014_x86_64
  )
  foreach(_minor RANGE 5 ${_glibc_minor})
    list(APPEND _platforms --platform "manylinux_2_${_minor}_x86_64")
  endforeach()
endif()

file(REMOVE_RECURSE "${_site}")
message(
  STATUS
  "Installing the Python tool runtime (${GF_PY_REQUIREMENTS}) for Python "
  "${GF_PY_VERSION} into ${_site}"
)
execute_process(
  COMMAND
    "${GF_PY_BUILD_PYTHON}" -m pip install --quiet --no-input --disable-pip-version-check
    --no-compile --target "${_site}" --only-binary=:all: --implementation cp --python-version
    "${GF_PY_VERSION}" --abi "${_abi}" ${_platforms} ${GF_PY_REQUIREMENTS}
  COMMAND_ERROR_IS_FATAL ANY
)
# Console scripts pip wrote for the build machine's Python: not used, and their
# #! lines point at it.
file(REMOVE_RECURSE "${_site}/bin" "${_site}/Scripts")
file(
  COPY "${GF_PY_SDK_SRC}/gompeifield"
  DESTINATION "${_site}"
  PATTERN "__pycache__"
  EXCLUDE
  PATTERN "*.pyc"
  EXCLUDE
)
