# Ground Truth

> **Status:** design draft. Sizing numbers below are first estimates, to be measured in [Stage 1](../stages/STAGE-1-ground-truth-tags.md) before we rely on them.

Ground Truth is an **outside-in** tracking system: cameras fixed around the field watch the robots and estimate each robot's pose on the field. Robot sensors aren't used. It gives teams an independent reference to check odometry and vision pose estimates against. It also gives a live, stitched view of the field that AdvantageScope can show.

## Goals

| Goal | Target (first estimate) |
|---|---|
| Position accuracy, robots with tags | ≤ 3 cm RMS, ≤ 6 cm at the 95th percentile, everywhere the field has coverage |
| Heading accuracy, robots with tags | ≤ 1° RMS |
| Position accuracy, ML fallback (no tags) | ≤ 15 cm RMS |
| Latency, exposure → NT4 publish (tags) | ≤ 50 ms at the 95th percentile |
| Update rate | ≥ 30 Hz per robot |
| Robots tracked | 6 at once (a full match), plus up to 4 more for practice |
| Identity | Correct team number on ≥ 99% of tracked frames with tags. Fewer than 1 ID swap per 10 minutes without tags |

## Hardware

### Cameras

- **Sensor:** global shutter (no rolling-shutter skew on fast robots), monochrome for the tag path and colour for the ML fallback and video. Options:
  - **USB UVC global-shutter cameras** (OV9281-class, 1280×800): cheap and work on both OSes. No hardware trigger on most models.
  - **GigE Vision / USB3 Vision industrial cameras** (1920×1200-class): hardware trigger, PTP on GigE models, and good drivers through GenICam. Recommended for the reference rig.
- **Sync:** one hardware trigger line fanned out to every camera is preferred. Failing that, PTP-timestamped frames from GigE cameras. Failing that, host timestamps with the higher uncertainty recorded (see [Architecture: Time](../ARCHITECTURE.md#time)).
- **Mounting:** as high as the venue allows (truss, ceiling or poles at ≥ 3.5 m), pointed down at the field. The steeper the view, the larger a horizontal robot tag looks and the less robots block each other.

### Coverage sizing (first estimate)

A 36h11 tag has 8×8 data cells inside a 1-cell black border, so 10 cells edge to edge. For reliable decoding we want at least ~2–3 px per cell, so **≥ 25 px across the tag** in the image after foreshortening.

Pixel footprint at range *d*, horizontal FOV *θ*, image width *W*: `d · 2·tan(θ/2) / W`.

| Rig | Max range | Footprint | 165 mm (6.5 in) tag, viewed straight on | Viewed from 4 m height at max range |
|---|---|---|---|---|
| 1 camera per corner, 1280 px, 90° FOV | 10 m | 15.6 mm/px | ~11 px ✗ | ~4 px ✗ |
| 8 cameras around the field, 1600 px, 70° FOV | 6 m | 5.3 mm/px | ~31 px ✓ | ~17 px (marginal) |
| 8–12 ceiling cameras, 1920 px, 70° FOV, ≤ 5 m slant range | 5 m | 3.6 mm/px | ~45 px ✓ | ~40 px ✓ (steep view) |

So four corner cameras aren't enough for tags. The reference rig plans **8–12 cameras**, mounted high, each covering one zone with overlap. Every point on the floor should be seen by **≥ 2 cameras** so it can be triangulated. Stage 1 starts with a half field and measures these numbers.

### Robot tags

- Each robot carries one or more **36h11 tags in a reserved ID range** (proposed: IDs 100–399) that never overlaps the season's field tags. A single detector then handles both, and calibration can't confuse them.
- Recommended mount: a horizontal tag on top of the robot (e.g. 165 mm, on a rigid flat plate), plus optional tags on the sides for low cameras. The tag offsets from the robot centre are entered once per robot in the field config. Teams that can't mount on top can use side tags only, with lower accuracy.
- The field config maps `tag ID → team number + tag-to-robot transform`. A robot with several tags is solved as one rigid body.

### Compute

- The hub machine runs Ground Truth. AprilTag detection on the CPU takes a few ms per 1280×800 frame on a modern x86 core (to be measured). 8–12 cameras at 30–60 fps need a mini PC with ≥ 8 cores.
- The ML fallback wants a GPU (NVIDIA through ONNX Runtime/TensorRT on Ubuntu, DirectML on Windows) or a lower frame rate on the CPU.
- Later option: detect at the camera, using GompeiVision modules or small computers per camera group, and send only detections to the hub. The pipeline below doesn't care where detection runs.

## Calibration

1. **Intrinsics, per camera, once:** a ChArUco board through the `calibrate-intrinsics` action. Results are stored by camera serial number, so a camera can move to another mount and keep its calibration.
2. **Extrinsics, per installation:** the `solve-extrinsics` action finds the field AprilTags in every camera, gets an initial pose for each camera from PnP against the field layout, then refines all cameras together with bundle adjustment. Shared tags, and optionally a tag board walked across the field ("wand"), tie the cameras together.
3. **Health check, all the time:** the field tags stay visible during use. Reprojection residuals for each camera get published and shown, and a camera that got bumped shows up as `degraded`. Then you re-run `solve-extrinsics` for that one camera.

Calibration sets are versioned and stored in the tool's data dir. Every recording logs which calibration set was used.

## Pipeline

```
 trigger ─▶ capture (per camera, timestamped)
              │
              ├─▶ tag path ─▶ undistort corners ─▶ AprilTag detect (36h11)
              │                    │
              │                    └─▶ field tags  ──▶ calibration health
              │                    └─▶ robot tags  ──▶ multi-view corner triangulation
              │                                         └─▶ rigid-body robot pose (SE(2), with known tag height)
              │
              ├─▶ ML path (fallback) ─▶ robot/bumper detection ─▶ ground-plane projection
              │                         └─▶ bumper colour (alliance) + number OCR (team)
              │
              └─▶ video path ─▶ encode raw feeds; warp to floor plane ─▶ stitched top-down mosaic
                                         │
 tag + ML measurements ─▶ tracker (one EKF per robot, SE(2) constant-acceleration model)
                          + data association (gated nearest neighbour; JPDA if needed)
                          + ID assignment (tag ID > OCR > track continuity)
                                         │
                                         ▼
                                NT4 publish + overlays on video
```

Key choices:

- **Robots are planar.** Robots drive on the floor, so poses are solved in SE(2) with known tag heights. That makes it better conditioned than a full 6-DoF solve. A full `Pose3d` is still published, with z and roll/pitch kept from the tag mounts, so 3D views look right. Optionally, a robot can be flagged as "may tip" for a 6-DoF solve.
- **Triangulate, don't average.** When two or more cameras see the same tag in the same frame time, solve from all corners together. With only one camera, fall back to single-view PnP with larger covariance.
- **The tracker owns identity.** Measurements update tracks, and tracks have team numbers. A tag detection locks the ID. OCR votes over several frames. Track continuity carries ID through occlusion, with covariance that grows while unseen.
- **Every output has covariance.** The confidence topic comes from it, so robot code can weight ground truth properly.

## Outputs

NT4, under `/GompeiField/ground-truth/`:

| Topic | Type | Notes |
|---|---|---|
| `robots/poses` | `struct:Pose3d[]` | All tracked robots, in the same order as `robots/teams`. Drop-in for AdvantageScope's 3D field |
| `robots/teams` | `int[]` | Team number for each entry in `robots/poses` |
| `robots/<team>/pose` | `struct:Pose3d` | Per robot, timestamped at exposure time, not publish time |
| `robots/<team>/pose2d` | `struct:Pose2d` | For 2D field views and robot code |
| `robots/<team>/covariance` | `double[]` | 3×3 covariance (x, y, θ), row-major |
| `robots/<team>/source` | `string` | `tags`, `ml` or `coasting` |
| `cameras/<n>/status` | `string` | `ok`, `degraded:<reason>` or `offline` |
| `cameras/<n>/reprojection_px` | `double` | Live calibration health |
| `latency_ms` | `double` | Exposure → publish, rolling p95 |

Media, advertised under `/GompeiField/ground-truth/streams/` using the [stream advertisement spec](../advantagescope-live-video.md#stream-advertisement-spec):

- `stitched`: top-down mosaic of the field from every camera's floor-plane warp, with optional overlays (robot outlines, team numbers, covariance ellipses).
- `camera-<n>`: each camera's raw view, with optional detection overlays.

A practice robot can subscribe to `robots/<its team>/pose` over NT4 and log it next to its own pose estimate. That makes odometry and vision error visible in AdvantageScope with no extra tooling.

## Video transport comparison

Ground Truth serves its streams itself. The question is which format the AdvantageScope Live Video tab and the dashboard should use.

| | MJPEG over HTTP | H.264 over WebSocket + WebCodecs | WebRTC |
|---|---|---|---|
| Latency (LAN) | Low (one frame encode/decode) | Low (no B-frames, short GOP, decode on arrival) | Lowest, and it adapts to network congestion |
| Bandwidth, 1080p30 | High (~30–60 Mbit/s) | Low (~4–8 Mbit/s) | Low (~4–8 Mbit/s) |
| Multiple streams over WiFi | Poor, saturates quickly | Good | Good |
| Electron/Chromium support | `<img>` or fetch, trivial | WebCodecs `VideoDecoder` (Chromium ≥ 94). H.264 needs Electron's proprietary codecs, which is the default build. **Check this in AdvantageScope's Electron version** | Built in |
| WPILib CameraServer compatible | **Yes**, the same format | No | No |
| Timestamps per frame | Custom header or side channel | Easy: framing carries the capture timestamp | RTP timestamps; capture-time mapping needs extra work |
| Server complexity | Very low | Low–medium (encode, frame, send) | High (signalling, ICE/DTLS/SRTP, a library like libdatachannel or GStreamer `webrtcbin`) |
| Recording the same stream | Big files | Remux straight to MP4 | Needs re-capture |

**Recommendation:** use **H.264 over WebSocket with WebCodecs** as the main format. It has low bandwidth, low latency, exact capture timestamps per frame (which the tab needs to line up with the log timeline), and a simple server. Add **MJPEG** as the fallback format every stream can also offer. That keeps the tab compatible with WPILib CameraServer and with machines whose decoders fail. Hold WebRTC for later: if Stage 2 finds WiFi congestion makes the WebSocket stream unusable, its congestion control is worth the added complexity.

Encoding: hardware encoders where available (NVENC, Intel Quick Sync and AMD AMF, all through FFmpeg or GStreamer), and `x264` with `zerolatency` as the software fallback. Settings: no B-frames, keyframe every 1–2 s, plus a keyframe on request when a client joins.

## Validation

- **Synthetic:** the scene generator described in [Testing and CI](../TESTING-AND-CI.md#ground-truth) gives exact ground truth for CI.
- **Surveyed test robot:** a robot or cart carries a tag plate with its offsets measured. It's moved to surveyed floor marks (tape measure or laser measure from field features), and Ground Truth's poses are compared against the marks.
- **Against odometry:** short, slow drives where wheel odometry plus a gyro is trusted over a few metres, as a check on drift and scale.
- **Latency:** a blinking LED with a known trigger time, visible to the cameras. Measure trigger → NT4 publish.

## Risks

| Risk | Mitigation |
|---|---|
| Venues have nowhere high to mount cameras | Design for light-stand poles with a minimum height in the docs. Measure how accuracy drops with lower mounts |
| Teams won't put tags on robots | The ML fallback, plus a cheap printable tag plate design that fits common bumper and frame layouts |
| Cameras get bumped during the day | Live reprojection health, plus a re-solve for one camera |
| Windows timestamps too loose | Hardware triggers, or limit Windows to "video + coarse tracking" in the docs |
| CPU budget at 12 cameras | Measure early. Lower the tag frame rate, crop to regions of interest around tracks, or detect at the cameras |
