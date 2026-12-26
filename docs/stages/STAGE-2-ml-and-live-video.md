# Stage 2: ML fallback, full field and Live Video tab

> **Status:** not started. Needs Stage 1. Designs: [tools/ground-truth.md](../tools/ground-truth.md), [advantagescope-live-video.md](../advantagescope-live-video.md).

## Goal

Track robots that don't carry tags, cover a full field, and get a generic Live Video tab into AdvantageScope (upstream if the maintainers agree, our fork until then).

## Deliverables

### Ground Truth

- Robot and bumper detection model (training data from Stage 1 recordings, labelled), exported to ONNX, running on NVIDIA (TensorRT/CUDA), DirectML (Windows) and CPU
- Bumper colour (alliance) and number OCR, with votes over several frames, fed into the tracker's ID assignment
- Full-field rig: 8–12 cameras, using the coverage measurements from Stage 1
- Overlay rendering on the stitched stream (outlines, team numbers, covariance)

### Live Video

- `schemas/nt-stream-1.schema.json` plus a reference publisher and parser (TypeScript and Python)
- Discussion opened with the AdvantageScope maintainers (issue or discussion), and their answer recorded in the doc
- Prototype in `Team-190/AdvantageScope` (`live-video` branch): source discovery, `ws-h264` through WebCodecs, MJPEG fallback, frame ring buffer for scrubbing, status per feed
- Upstream PR in the shape agreed in the discussion. Overlays come as a separate follow-up PR

## Tasks

1. Label a detection dataset from Stage 1 recordings, plus at least one other venue or lighting setup.
2. Train and evaluate the detector. Check inference speed on each platform.
3. OCR and colour classification. Fuse them into ID assignment, and measure ID swaps.
4. Full-field rig install and calibration, with accuracy measured across the whole field. Check that ceiling cameras over the middle stay calibrated through [robots as links](../tools/ground-truth.md#robots-as-links), and add marks on central field elements where they don't.
5. Write the stream spec doc and the reference parser.
6. Open the AdvantageScope discussion **before** building the tab.
7. Build the tab prototype and its tests (against mock streams and against Ground Truth).
8. Open the upstream PR. Respond to review.

## Tests that must exist

The ML fallback unit rows, ID-swap thresholds on synthetic scenes without tags, stream spec contract tests, and Live Video tab tests against mock MJPEG and H.264 sources (see [Testing and CI](../TESTING-AND-CI.md#dashboard-and-advantagescope-tab)).

## Exit criteria

- [ ] Robots without tags tracked at ≤ 15 cm RMS, with fewer than 1 ID swap per 10 minutes over a recorded 6-robot practice session.
- [ ] Full-field coverage map shows ≥ 2 cameras on every floor point.
- [ ] The Live Video tab shows Ground Truth's stitched stream and a plain CameraServer stream side by side, lined up with live NT4 data, with timeline scrubbing over the buffered window.
- [ ] Upstream PR opened, following the maintainers' guidance (merge depends on them and isn't a requirement of this stage).
