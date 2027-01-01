# D7: The field solve uses GTSAM, and lives in GompeiField

**Status:** accepted, 2026-12-31, provided it builds on Windows

## Decision

Ground Truth's field solve and re-localization use GTSAM 4.3.0. The code is part of Ground Truth, not of the shared GompeiSolve library. Robots don't run it.

## Why

- **GTSAM:** it has robust losses, outlier rejection and covariances, and TagSLAM shows it suits this problem. It's BSD, and Boost is optional. The [trial](../tools/gtsam-trial.md) found a tag 5 cm out of place to within 1 cm, with our Eigen.
- **Here:** Ground Truth is the only project that needs it. In a shared library, robot code would carry a heavy dependency for nothing.
- **Not on the robot for now:** the hub has time and processing power to spare, and a robot's coprocessor doesn't. Solving all its cameras together with the gyro's heading should cover most of what a graph would add there.

## Not chosen

- **Ceres:** also suits a batch solve, and is the fallback if Windows fails. Untested with Eigen 5.
- **TagSLAM itself:** a ROS 2 package, and our tools don't run on ROS.
- **Our own sparse solver:** a large job others have done well.

## Consequences

- GTSAM must be built against our Eigen, never its own copy.
- We write our own corner factor, because GTSAM's lens models don't cover GompeiLens'.
- CI has to cache GTSAM.
- If robots need a graph later, this decision and GompeiSolve's D3 get looked at again.
