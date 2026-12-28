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
| Re-localization | A camera bumped within the automatic limits is back to `ok` within 10 s, and robot accuracy is back within the targets above |

## Hardware

### Cameras

- **Sensor:** global shutter (no rolling-shutter skew on fast robots), monochrome for the tag path and colour for the ML fallback and video. Options:
  - **USB UVC global-shutter cameras** (OV9281-class, 1280×800): cheap and work on both OSes. No hardware trigger on most models.
  - **GigE Vision / USB3 Vision industrial cameras** (1920×1200-class): hardware trigger, PTP on GigE models, and good drivers through GenICam. Recommended for the reference rig.
- **Sync:** one hardware trigger line fanned out to every camera is preferred. Failing that, PTP-timestamped frames from GigE cameras. Failing that, host timestamps with the higher uncertainty recorded (see [Architecture: Time](../ARCHITECTURE.md#time)).
- **Mounting:** two kinds of camera.
  - **Ceiling cameras** (most of the rig): on the ceiling or a truss, pointing **straight down**. A straight-down view makes a robot's top tag look its largest, keeps robots from blocking each other, and makes the stitched top-down view nearly free. These cameras don't see the field's wall tags at all.
  - **Bridge cameras** (a few, proposed 2, on different sides of the field): mounted high but tilted, so each sees some of the season's **wall tags** and some of the **upward marks** (see [Field marks](#field-marks)) at once. They tie the ceiling cameras to the frame robot code uses. See [Calibration](#calibration).

### Coverage sizing (first estimate)

A 36h11 tag has 6×6 data cells inside a 1-cell black border, so its black square is 8 cells across. It also needs a 1-cell white border, which makes 10 cells edge to edge. Tag sizes here are the width of the black square. For reliable decoding we want about 3 px per cell, so **≥ 25 px across the black square** in the image after foreshortening.

Pixel footprint at range *d*, horizontal FOV *θ*, image width *W*: `d · 2·tan(θ/2) / W`.

| Rig | Max range | Footprint | 165 mm (6.5 in) tag, viewed straight on | Viewed from 4 m height at max range |
|---|---|---|---|---|
| 1 camera per corner, 1280 px, 90° FOV | 10 m | 15.6 mm/px | ~11 px ✗ | ~4 px ✗ |
| 8 cameras around the field, 1600 px, 70° FOV | 6 m | 5.3 mm/px | ~31 px ✓ | ~17 px (marginal) |
| 8–12 ceiling cameras, 1920 px, 70° FOV, ≤ 5 m slant range | 5 m | 3.6 mm/px | ~45 px ✓ | ~40 px ✓ (steep view) |

So four corner cameras aren't enough for tags. The reference rig plans **8–12 cameras**, most of them on the ceiling pointing straight down, each covering one zone with overlap.

For a straight-down camera at height *H* above the floor, looking at a robot's top tag at height *h*, the patch of floor it sees is `2·(H − h)·tan(θ/2)` wide. Example: *H* = 6 m, *h* = 0.5 m, a 1920×1200 sensor with a 70° horizontal FOV:

- it sees about 7.7 m × 4.8 m
- at about 4 mm/px
- so a 165 mm top tag is ~41 px across ✓

A lower ceiling means smaller patches and more cameras.

- **Overlap:** neighbouring ceiling cameras' views should overlap. A robot in an overlap is seen twice, which improves its pose, and it ties those two cameras together in the calibration solve (see [Robots as links](#robots-as-links)).
- **Single view:** a single straight-down view of a tag at a known height still gives a good planar pose.
- **Target:** ≥ 2 cameras for most of the floor, not all of it.

Stage 1 starts with a half field and measures these numbers.

### Robot tags

- Each robot carries one or more **36h11 tags in a reserved ID range** (proposed: IDs 100–399) that never overlaps the season's field tags. A single detector then handles both, and calibration can't confuse them.
- **Mount: a horizontal tag on top of the robot** (e.g. 165 mm, on a rigid flat plate), since the ceiling cameras look straight down. The tag offsets from the robot centre are entered once per robot in the field config. Side tags are seen only by the bridge cameras, so they add little. Robots that can't carry a top tag are tracked by the ML fallback.
- The field config maps `tag ID → team number + tag-to-robot transform`. A robot with several tags is solved as one rigid body.

### Field marks

The ceiling cameras need something static to calibrate against, and they can't see the wall tags. So the field gets **upward marks**: small 36h11 tags facing up.

- **Where: mainly on top of field elements.** Elements stand all over the field, so their tops give marks to cameras over the middle, which robots alone would otherwise have to cover. Robots don't drive over them there.
- **Walls: optional extras.** Marks on top of the perimeter walls help edge cameras that have no element in view.
- **They move with the field.** A mark on an element that gets moved or rebuilt is followed or reported (see [Live re-localization](#live-re-localization)).
- **Placement:** marks at different heights (wall tops, taller element tops) make each camera's pose easier to pin down than marks all at one height.
- **IDs:** their own reserved range (proposed 400–499), apart from robot tags and the season's field tags.
- **Positions:** no measuring needed. Their positions are solved, as part of the as-built map.
- **The plate:** a printable plate design, with mounting notes, is a Stage 1 deliverable.

### Compute

- The hub machine runs Ground Truth. AprilTag detection on the CPU takes a few ms per 1280×800 frame on a modern x86 core (to be measured). 8–12 cameras at 30–60 fps need a mini PC with ≥ 8 cores.
- The ML fallback wants a GPU (NVIDIA through ONNX Runtime/TensorRT on Ubuntu, DirectML on Windows) or a lower frame rate on the CPU.
- Later option: detect at the camera, using GompeiVision modules or small computers per camera group, and send only detections to the hub. The pipeline below doesn't care where detection runs.

## Calibration

Two kinds of calibration:

- **Intrinsics:** the lens and sensor of one camera.
- **Extrinsics:** where each camera sits on the field.

Intrinsics rarely change. Extrinsics change whenever a camera gets bumped, a ceiling mount sags, or the field gets moved or rebuilt under the cameras, so Ground Truth keeps solving for them while it runs, not only at setup.

1. **Intrinsics, per camera, once:** a ChArUco board through the `calibrate-intrinsics` action. Results are stored by camera serial number, so a camera can move to another mount and keep its calibration. Lock the lens focus and zoom, since a turned ring changes the intrinsics.
2. **Field solve, per installation:** `solve-extrinsics` (details below) solves **every camera pose, every upward mark and every field tag together**. The season's tag layout is only a starting guess, and the result is the field as it was actually built.
3. **Live re-localization, all the time:** each camera keeps checking its pose against the marks and robots it sees. A small move is corrected automatically. A large move, or a fit that doesn't hold up, marks the camera `degraded` until a person looks at it.

Calibration sets are versioned and stored in the tool's data dir. Every change, automatic or manual, makes a new version with the reason it happened. Every recording logs which version was in use at each moment.

### The field solve

The idea comes from [TagSLAM](https://github.com/berndpfrommer/tagslam) ([paper](https://arxiv.org/abs/1910.00679)): treat calibration as one optimization over everything that's unknown, with every tag detection as a measurement.

- **Unknowns:**
  - the pose of every camera (ceiling and bridge)
  - the pose of every upward mark
  - the pose of every field tag
  - the robot's pose at each moment a robot tag was seen (see [Robots as links](#robots-as-links))
- **Measurements:** each tag corner seen by each camera. Its reprojection error goes through a robust loss, so a bad detection can't pull the solution far.
- **Priors:**
  - **Field tags:** their pose in the season's layout, with an uncertainty (proposed: 2 cm and 1°, set per tag in the field config).
  - **Robot tags:** each robot tag sits at its known height on a flat floor. That also helps pin down each ceiling camera's tilt and height.
  - **Optional:** points surveyed on the floor, as tight priors.

How the field frame reaches the ceiling cameras:

```
 wall tags (season layout, as priors)
     │  seen by
     ▼
 bridge cameras ──── see ────▶ upward marks on field elements (and walls)
                                   │  seen by
                                   ▼
                          ceiling cameras ◀── linked to each other by robots
                                              seen in both views at once
```

- **Start:** each camera begins from PnP (one camera's pose from known 3D points). Bridge cameras start from the wall tags, then the marks they see are placed, then ceiling cameras start from those marks, and so on outward. Then everything is solved together.
- **Wand:** a tag board walked or driven across the field during setup speeds this up. It ties cameras together before any robot has driven.

What you get:

- **Camera poses**, each with a covariance.
- **An as-built map** of the marks and field tags: where each one really is. Field tags off their layout position by more than a threshold are reported by ID, for example "tag 7 is 4 cm left of its layout position".
- **A WPILib `AprilTagFieldLayout` export** of the as-built map (the `export-tag-layout` action), with the field tags **and the upward marks**. Robot code can use it, so the robot's vision and Ground Truth agree on where the tags are.
  - The marks are real tags at solved positions, so a robot camera that sees one can use it too. Their IDs never clash with the season's.
  - Only field tags a bridge camera sees can be corrected. The rest stay at their layout positions.

The field frame is the wall tags' frame, the same one a robot's own vision uses. If the field moves under the ceiling, the marks on its walls move with it, and poses follow the field, not the ceiling.

### Robots as links

When a robot's top tag is seen by two cameras at once, that one sighting links those two cameras, because the robot was in one place. This is how TagSLAM uses moving bodies.

- Robots passing through overlaps tie the ceiling cameras into one network.
- This matters most over the middle of the field, where cameras see few or no marks.
- Every sighting adds one unknown (the robot's pose at that moment). So the solve uses a selection of sightings, spread over the field and over time, not every frame.
- Robot tag offsets on the robot don't need to be exact for this. Only the tag itself has to be the same rigid thing in both views.

### Live re-localization

Every camera keeps a short window of its mark detections, plus recent robot sightings it shared with neighbouring cameras.

1. **Watch.** Each frame, check the camera's stored pose against the marks it sees. Reprojection error is published (`cameras/<n>/reprojection_px`). A camera with no marks in view is checked against its neighbours whenever a robot passes through their shared overlap.
2. **Decide what moved:**
   - **A bumped camera** shifts *every* mark it sees, the same way, in that camera only.
   - **A moved mark** looks moved in *every* camera that sees it.
   - **The whole field moved** under the ceiling: all the marks move together, in every camera, and the bridge cameras still see the marks and wall tags in the same relation to each other.
3. **Act:**
   - **Camera moved a little** (proposed limits: 10 cm and 3°, to tune on the rig) **and the new fit is good:** re-solve that camera's pose with the map held fixed. Apply it as a new calibration version and log the event. Status goes `relocalizing` → `ok`.
   - **Camera moved a lot, the fit is poor, or it has too little to go on:** status `degraded:<reason>`. The proposed pose is shown on the dashboard for a person to accept (`accept-camera-pose`) or to fix with a full `solve-extrinsics`.
   - **One mark or field tag moved:** update it in the as-built map, within its prior. A move past its prior is reported, not applied silently.
   - **The field moved:** re-solve the map from the bridge cameras, then re-place the ceiling cameras. Logged as one event and one calibration version.
4. **Protect the poses.** While a camera is `relocalizing` or `degraded`, its measurements are left out of tracking, so a wrong camera pose never turns into a wrong robot pose.

A slow background pass re-runs the full field solve at a low rate, a few times a minute, over recent detections. It keeps the as-built map and every camera pose consistent with each other.

**Limit:** a camera over the middle with no marks in view can only be checked while robots move through its overlaps. When the field is empty, it can't tell it was bumped until the next robot passes. Marks on central field elements make this window smaller.

### OpenCV

Ground Truth uses [OpenCV](https://opencv.org) (Apache 2.0) for the standard camera work: lens distortion, projection, ChArUco calibration, single-camera pose (PnP), and image reading, drawing and warping. It's WPILib's prebuilt package, pinned in `versions.json`. The rest of the code calls it through Ground Truth's own camera functions, which use Eigen types and store camera poses as camera → field. OpenCV's poses go the other way, so they're converted in one place.

The field solve, tracking and re-localization are Ground Truth's own.

### Units

Single quantities (tag sizes, heights, angles, times) use WPILib's C++ units library, e.g. `units::meter_t`, so mixing up units doesn't compile. Eigen vectors and poses hold plain `double`s, always in metres. Only the units headers are taken from WPILib's `wpimath` package, because it carries its own copy of Eigen.

### Solver

Ground Truth doesn't depend on TagSLAM itself, which is a ROS 2 package, because GompeiField tools don't run on ROS. It builds the same kind of problem directly in C++:

- **[GTSAM](https://github.com/borglab/gtsam)** (BSD), the factor-graph library TagSLAM uses. Its incremental solver (iSAM2) fits the always-running case.
- **[Ceres Solver](https://github.com/ceres-solver/ceres-solver)** (BSD) is the alternative for the batch solve.

Pick one in Stage 1, after checking that it builds and runs on Windows (MSVC) as well as Ubuntu.

## Pipeline

```
 trigger ─▶ capture (per camera, timestamped)
              │
              ├─▶ tag path ─▶ undistort corners ─▶ AprilTag detect (36h11)
              │                    │
              │                    └─▶ marks + field tags ──▶ calibration health + re-localization
              │                    └─▶ robot tags  ──▶ multi-view corner triangulation (+ links between cameras)
              │                                         └─▶ rigid-body robot pose, solved twice: 2D (SE(2), known tag height) and 3D (6-DoF)
              │
              ├─▶ ML path (fallback) ─▶ robot/bumper detection ─▶ ground-plane projection
              │                         └─▶ bumper colour (alliance) + number OCR (team)
              │
              └─▶ video path ─▶ encode raw feeds; warp to floor plane ─▶ stitched top-down mosaic
                                         │
 tag + ML measurements ─▶ tracker (per robot: a 2D EKF, constant-acceleration model, for pose and velocity; and a 3D pose filter)
                          + data association (gated nearest neighbour; JPDA if needed)
                          + ID assignment (tag ID > OCR > track continuity)
                                         │
                                         ▼
                                NT4 publish + overlays on video
```

Key choices:

- **Two poses, 2D and 3D, both measured.** Every robot is solved twice from the same tag corners:
  - **2D** (`pose2d`): SE(2), assuming the robot is flat on the floor with its tags at known heights. It's the better-conditioned solve, so it's the reference for x, y and heading, and the accuracy targets apply to it.
  - **3D** (`pose`): a full 6-DoF solve with no flat-floor assumption. Its z, roll and pitch are measured, not filled in from the tag mounts, so its covariance shows how good the 3D pose really is, and tipping or climbing shows up.
- **3D is weak from one straight-down camera.** Tilting a flat tag seen from right above barely changes its image, so roll and pitch are poorly known and can flip sign. Overlapping views, bridge cameras, or robot tags at different heights or angles improve it. The 3D covariance has to reflect this. Stage 1 measures 3D accuracy before setting any target for it.
- **Without tags there's no 3D measurement.** For `ml`, `pose` assumes a flat floor, with a large z, roll and pitch covariance.
- **Velocity comes from the 2D tracker**, not from differencing published poses.
- **Triangulate, don't average.** When two or more cameras see the same tag in the same frame time, solve from all corners together. With only one camera, solve from that view alone, with larger covariance.
- **The tracker owns identity.** Measurements update tracks, and tracks have team numbers. A tag detection locks the ID. OCR votes over several frames. Track continuity carries ID through occlusion, with covariance that grows while unseen.
- **Every robot pose has covariance.** Robot code can use it to weight ground truth properly. There's no separate confidence number.

## Outputs

NT4, under `/GompeiField/groundtruth/`:

| Topic | Type | Notes |
|---|---|---|
| `robots/poses` | `struct:Pose3d[]` | All tracked robots, in the same order as `robots/teams`. Drop-in for AdvantageScope's 3D field |
| `robots/teams` | `int[]` | Team number for each entry in `robots/poses` |
| `robots/<team>/pose` | `struct:Pose3d` | The 3D (6-DoF) solve. Every per-robot topic is timestamped at exposure time, not publish time |
| `robots/<team>/pose2d` | `struct:Pose2d` | The 2D (flat-floor) solve, for 2D field views and robot code. Not just `pose` flattened, so the two can differ slightly |
| `robots/<team>/velocity` | `struct:ChassisSpeeds` | vx, vy (m/s) and ω (rad/s), **field-relative** |
| `robots/<team>/covariance` | `double[]` | Covariance of `pose`: 6×6 (x, y, z, roll, pitch, yaw), row-major, metres and radians |
| `robots/<team>/covariance2d` | `double[]` | Covariance of `pose2d`: 3×3 (x, y, θ), row-major, metres and radians |
| `robots/<team>/source` | `string` | `tags`, `ml` or `coasting` |
| `cameras/<n>/status` | `string` | `ok`, `relocalizing`, `degraded:<reason>` or `offline` |
| `cameras/<n>/reprojection_px` | `double` | Live calibration health |
| `cameras/<n>/pose` | `struct:Pose3d` | The camera's solved pose, so AdvantageScope can show where every camera is |
| `calibration/version` | `string` | The calibration version in use. Changes whenever a camera or tag is re-solved |
| `field/tags` | `struct:Pose3d[]` | The as-built map (field tags and upward marks), in the same order as `field/tag_ids` |
| `field/tag_ids` | `int[]` | Tag ID for each entry in `field/tags` |
| `latency_ms` | `double` | Exposure → publish, rolling p95 |

Media, advertised under `/GompeiField/groundtruth/streams/` using the [stream advertisement spec](../advantagescope-live-video.md#stream-advertisement-spec):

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
| Teams won't put tags on robots, or can't fit one on top | The ML fallback, plus a cheap printable top-plate design that fits common frame layouts |
| Cameras get bumped during the day | Live re-localization fixes small moves by itself. Large ones mark the camera `degraded`, and its measurements stay out of tracking |
| A ceiling camera over the middle sees no marks | Marks on central field elements; robots as links through overlaps; the gap is documented (a bump shows up when the next robot passes) |
| A bridge camera is lost or bumped, and the frame drifts | At least two bridge cameras, on different sides. The map stays put while one is re-placed from the other and the marks |
| Marks get knocked off or moved | Each mark is checked by several cameras. A moved mark is followed or reported, and a missing one just drops out |
| Automatic re-localization hides a real problem, or settles on a wrong pose | Limits on how far it may move on its own, a fit-quality gate, a new calibration version for every change, and the event shown on the dashboard |
| A camera has too little to re-localize from | Coverage planning puts marks in as many views as possible, and robots link the rest. Below that, the camera is `degraded`, not guessed |
| The practice field doesn't match the season layout | The field solve treats the layout as a prior, reports tags that are off, and exports the as-built map for robot code |
| Windows timestamps too loose | Hardware triggers, or limit Windows to "video + coarse tracking" in the docs |
| CPU budget at 12 cameras | Measure early. Lower the tag frame rate, crop to regions of interest around tracks, or detect at the cameras |
