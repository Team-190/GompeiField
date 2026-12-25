# gompeifield_common: small helpers shared by the hub and the C++ SDK
# (SHA-256/HMAC/PBKDF2, random tokens, whole-file and atomic file I/O).
# No third-party dependencies, so the SDK stays light.

add_library(gompeifield_common STATIC
  src/crypto.cpp
  src/files.cpp)
add_library(gompeifield::common ALIAS gompeifield_common)
target_include_directories(gompeifield_common PUBLIC include)
gf_target_defaults(gompeifield_common)
