# GTSAM trial build

> Run on 2026-12-31, and kept as a record. **Linux only.** Windows is still to do. First done for GompeiSolve, then moved here when GTSAM was dropped from the robot ([D7](../decisions/D7-field-solve-gtsam.md)).

**Result: GTSAM 4.3.0 builds and works with Eigen 5.0.1**, with no changes to its source.

## What was tried

| | x86-64 | ARM64 |
|---|---|---|
| Compiler | GCC 16.2, C++20, release | The same, cross-compiled |
| Library | Builds, no warnings, 4.5 min with 14 jobs | Builds, 5 min |
| [Our check](../../experiments/gtsam-trial/trial.cpp) | Passes | Passes, **in an emulator** |
| GTSAM's own tests | 303 of 305, see below | Not run |

Static library, without Boost, TBB, the unstable folder or `march=native`. The library is 35 MB, and the check program is 5.7 MB.

## Our check

A simulated robot drives past six tags, with 0.3 px of corner noise. One tag is really 5 cm away from the layout.

| Part | x86-64 result |
|---|---|
| A corner factor of our own | Derivatives match numerical ones |
| Field map, 60 poses and 1160 corners | Tag error from 50 mm to 8 mm, in about 16 ms |
| The same with 5% wrong corners | 485 mm with plain least squares, 7 mm with `GncOptimizer`, in about 0.4 s |
| Smoother over 20 poses, batch | Worst error 11 mm, typically 1.5 ms per step |
| The same, incremental | Worst error 11 mm, typically 0.05 ms per step |

- Times are from a desktop. **They say nothing about an Orange Pi 5.** Emulator times are meaningless.
- On ARM the simulated noise came out different, and the incremental smoother's worst error was 26 mm against 15 mm for batch. That's one run. Only the batch solve matters for the field, and the smoother results are kept in case robots need one later.

## GTSAM's own tests

The same tests were built with GTSAM's own Eigen 3.4.0 as a control.

| Test | Eigen 5.0.1 | Eigen 3.4.0 | Cause |
|---|---|---|---|
| `testWnoaFactor` | Fails | Fails | Start-up order in static builds, see below |
| `testSfmBalBenchmark` | Doesn't link | Doesn't link | A function defined twice. Benchmark code only |
| Five others, and a benchmark helper | Need a warning allowed | Build | GCC 16 says Eigen 5 code "may be used uninitialized", and GTSAM treats warnings as errors. They pass once it's allowed |

So Eigen 5 causes no wrong results that these tests can see.

## Traps found

- **No GTSAM maths in global variables.** In a static build, a global `Pose2::Expmap(...)` runs before GTSAM's own constants are set, and silently gives a translation of `0 0`. The same line inside `main` is right. This is what breaks `testWnoaFactor`.
- **`PlanarProjectionFactor` wants the camera in optical axes** (z out of the lens). Its comment, "oriented parallel to pose2 zero i.e. +x", reads as if x should be.
- **Tags behind the camera throw** by default, in the middle of a solve. Our corner factor has to catch it.
- **A custom factor needs `clone()`,** or GTSAM can throw when it copies the graph.
- **`WnoaFactor.h` doesn't compile on its own.** Include `NonlinearFactorGraph.h` first.

## Using it from CMake

GTSAM exports its targets, so a plain FetchContent of Eigen fails with `requires target "eigen" that is not in any export set`. An **imported** Eigen target works:

```cmake
# Before GompeiLens, which keeps an Eigen3::Eigen that already exists.
FetchContent_Declare(Eigen3 URL ... SOURCE_SUBDIR none OVERRIDE_FIND_PACKAGE)
FetchContent_MakeAvailable(Eigen3)
add_library(Eigen3::Eigen INTERFACE IMPORTED GLOBAL)
target_include_directories(Eigen3::Eigen INTERFACE ${eigen3_SOURCE_DIR})
set(GTSAM_USE_SYSTEM_EIGEN ON)
FetchContent_MakeAvailable(gtsam)
```

This was configured and compiled one GTSAM file against the right Eigen. The full builds above used an installed Eigen and `find_package`. It hasn't been tried together with GompeiLens or GompeiField.

## Still to do

- [ ] Windows with MSVC, the version CI uses.
- [ ] GCC 13, the oldest we support.
- [ ] With GompeiLens and WPILib's OpenCV in the same program.

To repeat it, install Eigen 5.0.1 and GTSAM with the settings in [The field solve](field-solve.md#building-gtsam), then build `experiments/gtsam-trial`. It exits with the number of failed checks.
