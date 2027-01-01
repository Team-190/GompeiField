# The field solve

> **Status:** design draft, no code yet. Part of [Ground Truth](ground-truth.md#the-field-solve). [D7](../decisions/D7-field-solve-gtsam.md) is why it uses GTSAM and why it lives here.

How Ground Truth finds where its cameras, marks and field tags really are. [Ground Truth](ground-truth.md#the-field-solve) says what's solved and when. This covers how.

A factor graph is a list of unknowns and a list of measurements, each touching a few of them. The solver finds the values that fit all the measurements best. [TagSLAM](https://github.com/berndpfrommer/tagslam) ([paper](https://arxiv.org/abs/1910.00679)) showed that a space full of tags is exactly that kind of problem.

## Who does what

| Part | Where |
|---|---|
| Tag corners | GompeiDetect, later. `detectTags` today |
| Lens maths and its derivatives | GompeiLens |
| Starting poses (PnP), triangulation, robot solves | GompeiSolve |
| The graph, its measurements, and deciding what to re-solve | Here |

It runs on the hub. Camera nodes only send corners, so they don't need GTSAM.

## Jobs

All with the same code. Only what's unknown changes.

| Job | Unknown |
|---|---|
| Full field solve | Ceiling and bridge cameras, marks, field tags, robot sightings |
| Re-localize one bumped camera | That camera |
| Map a practice field from a robot's log | Tags and robot poses |
| Calibrate a robot's camera mounts from its log | Mounts and robot poses |

The last two are offline, and won't be in the first version. They'd export a tag layout or mounts for robot code to use, so the robot benefits without running GTSAM.

## Measurements

| Factor | Connects | Source |
|---|---|---|
| **Tag corner** | Camera or robot, mount, tag | Ours, see below |
| Tag placement | Tag | GTSAM `PriorFactor`, from the uncertainty in the field config |
| Robot tag height, flat floor | Robot | A prior |
| Odometry, from a robot's log | Two robot poses | GTSAM `BetweenFactor`, with a robust loss for wheel slip |
| Camera mount | Mount | GTSAM `PriorFactor`, from CAD |
| Surveyed point, measured distance | Tag, camera | For tape-measure checks. TagSLAM has both |

### Why our own corner factor

GTSAM's projection factors come with its own lens classes. `PlanarProjectionFactor`, written for robotics competitions, takes `Cal3DS2`, which only has k1, k2, p1 and p2. GompeiLens' OpenCV model has 14 coefficients, and it has a fisheye model too. TagSLAM hit the same limit and wrote its own lens classes.

Ours calls GompeiLens for the pixel and its derivative, so every lens model works. `projectWithJacobian` with a zero rotation gives the derivative with respect to a point in the camera's frame, and the chain rule does the rest.

## Details that decide whether it works

- **The frame has to be pinned.** Something must hold the map in place: the layout priors, or one fixed tag. Without it the whole map can slide, and the solver fails or wanders.
- **Starting values matter.** Work outwards from known tags, as [Ground Truth](ground-truth.md#the-field-solve) describes. When one tag gives two possible poses, start from both and keep the better result.
- **Not everything can be measured.** Without some tilt, a robot on a flat floor can't separate its camera's height from the height of every tag. Report such directions, don't guess them.
- **Pick frames, don't use all of them.** Each adds an unknown pose. Spread them over the field and over angles.
- **Wrong tags:** robust losses always, then `GncOptimizer`, which gradually ignores what doesn't fit. In the [trial](gtsam-trial.md#our-check) it cut the error from 485 mm to 7 mm with 5% wrong corners.
- **Covariance needs converting.** GTSAM puts rotation first and measures errors in the body's own axes. Ground Truth publishes x, y, z, roll, pitch, yaw along the field's axes. One tested function converts. Skipping it gives numbers that look fine whenever a robot faces 0°.

## Tests

| Part | Tests |
|---|---|
| Corner factor | Derivatives against numerical ones for each lens model. Same answer as `PlanarProjectionFactor` with a lens both support. A tag behind the camera |
| Covariance conversion | Against the spread of sampled poses, with the robot turned |
| Field solve | Finds a tag moved by 5 cm to within 1 cm. Reports a frame that isn't pinned. Same result with frames in another order. 5% wrong tag ids |

## Building GTSAM

**4.3.0 works with Eigen 5 on Linux.** The [trial](gtsam-trial.md) has the details, the traps, and what's untested. Windows is the one that matters here, since the hub runs on it.

- **Use our Eigen, never GTSAM's copy.** GTSAM bundles 3.4.0, and `versions.json` pins 5.0.1. Two versions in one program can crash or corrupt memory without a warning. Set `GTSAM_USE_SYSTEM_EIGEN=ON`, and give it Eigen as an [imported target](gtsam-trial.md#using-it-from-cmake).
- **No GTSAM maths in global variables.** In a static build it can [silently give wrong poses](gtsam-trial.md#traps-found).
- **Turn off** `GTSAM_USE_BOOST_FEATURES`, `GTSAM_ENABLE_BOOST_SERIALIZATION`, `GTSAM_WITH_TBB`, `GTSAM_BUILD_UNSTABLE`, and the tests and examples.
- **Leave `GTSAM_BUILD_WITH_MARCH_NATIVE` off.** It changes memory alignment, so GTSAM and our code could disagree.
- **Cache it in CI.** It took about 5 minutes on a fast desktop.
