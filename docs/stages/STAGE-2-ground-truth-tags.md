# Stage 2: Ground Truth with tags, half field

> **Status:** not started. Needs Stage 0. Design: [tools/ground-truth.md](../tools/ground-truth.md).

## Goal

Track tagged robots on half a field with the accuracy and latency targets in the design. Publish their poses over NT4 and serve raw and stitched video. Prove the numbers with synthetic and recorded datasets in CI.

## Deliverables

- Reference camera rig for a half field: camera model, lenses, trigger wiring, mounts and minimum mount height, documented
- A robot tag plate design (printable, with mounting notes) and the reserved tag ID range in the field config schema
- `tools/ground-truth/`: capture (UVC + GenICam, trigger/PTP support), intrinsics and extrinsics calibration, calibration health, AprilTag pipeline, multi-view triangulation, SE(2) rigid-body solve, EKF tracker with tag-based ID, NT4 outputs, `ws-h264` + MJPEG stream servers, stitched top-down view
- `testing/scenes/`: synthetic multi-camera scene generator with exact ground truth
- First recorded dataset, with surveyed ground truth, in Git LFS
- Measured coverage and sizing table, replacing the estimates in the design doc

## Tasks

1. **Measure before building.** Set up 2–3 cameras on a tag board and measure detection range, pixels per tag at different view angles, CPU time per frame, and sync error (trigger vs. host timestamps). Update the sizing table in the design doc.
2. Pick the reference camera and rig. Order parts.
3. Scene generator, so the pipeline has test data before the rig is up.
4. Intrinsics calibration and storage by camera serial number.
5. Extrinsics: PnP from field tags, then bundle adjustment. Live reprojection health.
6. Tag pipeline and triangulation, unit tested on generator output.
7. Tracker and ID assignment.
8. NT4 outputs. Check them in AdvantageScope's 3D field.
9. Video: raw `ws-h264` + MJPEG, then the floor-warp mosaic for the stitched view.
10. Recorded dataset with a surveyed test robot. Add it to nightly CI, with a short slice on PRs.
11. Latency measurement with the LED rig. Add the latency threshold to CI.

## Tests that must exist

The Ground Truth unit rows and the [integration](../TESTING-AND-CI.md#ground-truth) section in Testing and CI, including accuracy and latency thresholds on synthetic data, and the recorded dataset replay in nightly CI.

## Exit criteria

- [ ] On the half-field rig, tagged robots tracked at ≤ 3 cm RMS position and ≤ 1° RMS heading against surveyed marks (or the targets have been revised, with the measurements to justify it).
- [ ] Exposure → NT4 latency ≤ 50 ms at the 95th percentile, measured on the rig.
- [ ] AdvantageScope's 3D field shows every tracked robot live from `robots/poses`, and a practice robot logs its ground truth next to its own odometry.
- [ ] Bumping one camera shows `degraded` within 10 s, and re-solving only that camera brings it back.
- [ ] Synthetic and recorded regression tests run in CI and fail when accuracy gets worse.
