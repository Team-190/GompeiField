# D1: Hub language is C++20

**Status:** accepted, 2026-12-24

## Decision

`gompeifieldd` is written in C++20 and built with CMake. It links WPILib's `ntcore` and `wpiutil` for the NT4 server.

## Why

- It uses the real NT4 server from WPILib instead of a reimplementation, so AdvantageScope and robot code behave exactly as they do against a robot.
- One toolchain for the hub and Ground Truth's hot path (capture, AprilTag detection, tracking), which has to be C++ anyway.
- Matches GompeiVision, so the team already has the build and debugging know-how.

## Not chosen

- **Java 21:** more students know it from robot code, and WPILib Java `ntcore` works well. But it needs a bundled JRE in both installers and splits the toolchain from Ground Truth.
- **Python:** fastest to write, but weaker for a long-running Windows service and harder to package.

## Consequences

- Tools don't have to be C++. The contract is the HTTP/JSON API plus NT4 (see [D2](D2-control-api-transport.md)), and the Python SDK is a first-class SDK.
- CI builds with GCC on Ubuntu and MSVC on Windows, with warnings as errors.
