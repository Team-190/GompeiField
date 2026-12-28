# Stage 1: Ground Truth with tags, half field

> **Status:** not started. Needs Stage 0. Design: [tools/ground-truth.md](../tools/ground-truth.md).

## Goal

Track tagged robots on half a field with the accuracy and latency targets in the design. Publish their poses over NT4 and serve raw and stitched video. Prove the numbers with synthetic and recorded datasets in CI.

## Deliverables

- Reference camera rig for a half field: camera model, lenses, trigger wiring, ceiling mounts pointing straight down, bridge camera placement, and minimum ceiling height, documented
- A robot top-plate design and an upward mark plate design (printable, with mounting notes), and both reserved tag ID ranges in the field config schema
- A mark placement guide for the season's field elements: which element tops get marks, and where wall marks help the edge cameras
- Per-tag layout uncertainty in the field config schema (the priors for the field solve)
- `tools/groundtruth/`: capture (UVC + GenICam, trigger/PTP support), intrinsics calibration, the joint field solve (ceiling and bridge camera poses, upward marks, field tags, robots as links), live re-localization, `export-tag-layout`, AprilTag pipeline, multi-view triangulation, rigid-body robot solves in 2D (SE(2)) and 3D (6-DoF), EKF tracker with tag-based ID and velocity, NT4 outputs (`struct:ChassisSpeeds` added to both SDKs), `ws-h264` + MJPEG stream servers, stitched top-down view
- `tools/groundtruth/scenes/`: synthetic multi-camera scene generator with exact ground truth
- First recorded dataset, with surveyed ground truth, in Git LFS
- Measured coverage and sizing table, replacing the estimates in the design doc

## Tasks

1. **Measure before building.** Set up 2–3 cameras on a tag board and measure detection range, pixels per tag at different view angles, CPU time per frame, and sync error (trigger vs. host timestamps). Measure the ceiling height and mounting options at the practice space. Update the sizing table in the design doc.
2. Pick the reference camera and rig. Order parts.
3. Scene generator, so the pipeline has test data before the rig is up.
4. Intrinsics calibration and storage by camera serial number.
5. Pick the solver (GTSAM or Ceres) after building it on Windows and Ubuntu. Then the field solve: bridge cameras from the wall tags, then marks, then ceiling cameras, then everything together with robot sightings as links. Report field tags that are off, and export the as-built layout.
6. Live re-localization: per-camera watching (marks, and robots through overlaps for cameras without marks), telling a bumped camera from a moved mark or a moved field, automatic re-solve within limits, `degraded` and `accept-camera-pose` beyond them, a calibration version for every change, and measurements left out of tracking while a camera isn't `ok`. Add the background field solve.
7. Tag pipeline and triangulation, unit tested on generator output.
8. Tracker and ID assignment.
9. NT4 outputs. Check them in AdvantageScope's 3D field.
10. Video: raw `ws-h264` + MJPEG, then the floor-warp mosaic for the stitched view.
11. Recorded dataset with a surveyed test robot. Add it to nightly CI, with a short slice on PRs.
12. Latency measurement with the LED rig. Add the latency threshold to CI.
13. Measure 3D accuracy (z, roll, pitch) with one camera and with overlapping cameras, and check that the 3D covariance matches the real error. Then decide whether to set a target for it.

## Tests that must exist

The Ground Truth unit rows and the [integration](../TESTING-AND-CI.md#ground-truth) section in Testing and CI, including accuracy and latency thresholds on synthetic data, and the recorded dataset replay in nightly CI.

## Exit criteria

- [ ] On the half-field rig, tagged robots tracked at ≤ 3 cm RMS position and ≤ 1° RMS heading against surveyed marks (or the targets have been revised, with the measurements to justify it).
- [ ] Exposure → NT4 latency ≤ 50 ms at the 95th percentile, measured on the rig.
- [ ] AdvantageScope's 3D field shows every tracked robot live from `robots/poses`, and a practice robot logs its ground truth next to its own odometry.
- [ ] Bumping one camera a little is corrected on its own: back to `ok` within 10 s, with robot accuracy back within the targets, and a new calibration version logged.
- [ ] Bumping one camera a lot shows `degraded` within 10 s, its measurements stay out of tracking, and accepting the proposed pose (or re-solving that camera) brings it back.
- [ ] Moving one upward mark a few centimetres is detected and followed by the as-built map. Moving the whole field under the ceiling is detected as one event, and poses follow the field.
- [ ] A ceiling camera with no marks in view, once bumped, is caught and corrected when a robot next drives through its overlap.
- [ ] The exported as-built layout, with the field tags and the upward marks, loads in WPILib.
- [ ] Synthetic and recorded regression tests run in CI and fail when accuracy gets worse.
