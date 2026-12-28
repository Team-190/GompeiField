# gf_target_defaults(<target>): warnings (optionally as errors) and sanitizers
# for GompeiField's own targets. Third-party targets are left alone.
function(gf_target_defaults target)
  if(MSVC)
    # /wd4702: MSVC reports unreachable code where inline code is compiled,
    # so external-header settings don't hide it, and debug builds raise it in
    # httplib and WPILib headers (a throw ahead of a fallback).
    target_compile_options(
      ${target}
      PRIVATE /W4 /wd4702 /permissive- /utf-8 /Zc:__cplusplus
    )
    target_compile_definitions(
      ${target}
      PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN
    )
    if(GOMPEIFIELD_WERROR)
      target_compile_options(${target} PRIVATE /WX)
    endif()
  else()
    target_compile_options(
      ${target}
      PRIVATE
        -Wall
        -Wextra
        -Wpedantic
        -Wshadow
        -Wconversion
        -Wsign-conversion
        -Wnon-virtual-dtor
        -Wold-style-cast
        -Woverloaded-virtual
        -Wnull-dereference
    )
    if(GOMPEIFIELD_WERROR)
      target_compile_options(${target} PRIVATE -Werror)
    endif()
    if(GOMPEIFIELD_SANITIZE)
      target_compile_options(
        ${target}
        PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all
      )
      target_link_options(${target} PRIVATE -fsanitize=address,undefined)
      if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        # GCC false positive inside libstdc++'s std::regex (used by jsoncons
        # for schema patterns) that only shows up with sanitizers on.
        target_compile_options(${target} PRIVATE -Wno-maybe-uninitialized)
      endif()
    endif()
  endif()
endfunction()
