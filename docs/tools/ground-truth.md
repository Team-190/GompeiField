# Ground Truth

> **Status:** design draft. Sizing numbers below are first estimates, to be measured before we rely on them.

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

The reference rig is planned around our practice space: a 54 × 27 ft (16.5 × 8.2 m) field under six ventilation ducts. The ducts run across the field's 27 ft width, about 12–13 ft (3.7–4.0 m) up. Everything here is calculated or taken from datasheets, listings and published tests. None of it has been measured on our hardware yet.

```
 PoE+ switch ──── hub machine
   │ one Ethernet cable per duct (data, power, clock sync)
   ├──────────────┬──────────── … 6 camera nodes, one per duct
 Pi 5           Pi 5
  ├─ camera A    ├─ camera C        USB, plus a trigger wire, to each camera
  └─ camera B    └─ camera D
```

### Cameras

- **Ceiling cameras:** 12 **OV9281 USB cameras** (UVC, 1280×800, monochrome, global shutter, external trigger input). Global shutter means no rolling-shutter skew on fast robots.
- **Lens:** M12, low distortion, **90° horizontal** (about 1.9 mm focal length). Many listings quote the diagonal angle, so check which one it is.
- **Exposure:** fixed and short, with the same settings on every camera.
- **Mounting:** two kinds of camera.
  - **Ceiling cameras** (most of the rig): at the ducts, pointing **straight down**. A straight-down view makes a robot's top tag look its largest, reduces how often robots block each other, and makes the stitched top-down view nearly free. These cameras don't see the field's wall tags at all.
  - **Bridge cameras** (a few, proposed 2, on different sides of the field): mounted high but tilted, so each sees some of the season's **wall tags** and some of the **upward marks** (see [Field marks](#field-marks)) at once. They tie the ceiling cameras to the frame robot code uses. See [Calibration](#calibration). They're not part of the 12, and they look across a longer range, so their model, lens and position are still open.

**Why not PoE industrial cameras?** A 1920×1200 GigE Vision camera, such as the Blackfly S BFS-PGE-23S3M-C (about $421), puts more pixels on a tag. At this height the camera count is set by how much floor each one sees, though, and both sensors have the same 1.6:1 shape. With equivalent lenses they cover the same patch, so the extra pixels wouldn't reduce the count. They'd make sense for a higher ceiling (around 6 m), where an OV9281 has almost no pixels to spare, and maybe for the bridge cameras.

### Coverage sizing (first estimate)

A 36h11 tag has 6×6 data cells inside a 1-cell black border, so its black square is 8 cells across. It also needs a 1-cell white border, which makes 10 cells edge to edge. Tag sizes here are the width of the black square. For reliable decoding we want about 3 px per cell, so **≥ 25 px across the black square** in the image after foreshortening.

For a straight-down camera with its lens at height *H*, looking at a robot's top tag at height *h*, with horizontal FOV *θ* and image width *W*:

- the patch it sees is `2·(H − h)·tan(θ/2)` wide
- the footprint of one pixel is that width divided by *W*

With a 90° lens, 1280×800 and a 165 mm tag:

| Lens height | Tag height | Patch | Footprint | Tag in the image |
|---|---|---|---|---|
| 12 ft (3.66 m) | 0.5 m | 20.7 × 12.9 ft (6.3 × 3.9 m) | 4.9 mm/px | ~33 px ✓ |
| 12 ft (3.66 m) | 1.0 m | 17.4 × 10.9 ft (5.3 × 3.3 m) | 4.2 mm/px | ~40 px ✓ |
| 13 ft (3.96 m) | 0.5 m | 22.7 × 14.2 ft (6.9 × 4.3 m) | 5.4 mm/px | ~31 px ✓ |
| 13 ft (3.96 m) | 1.0 m | 19.4 × 12.1 ft (5.9 × 3.7 m) | 4.6 mm/px | ~36 px ✓ |

- **Height is the lens height,** not the duct height. Hanging a camera lower shrinks its patch.
- **Tall robots set the spacing.** The patch shrinks as the tag gets higher, so the layout is sized for tags up to 1 m.
- **Four corner cameras aren't enough.** At 10 m with a 1280 px, 90° camera, a tag is only ~11 px, even viewed straight on.
- **Overlap:** neighbouring ceiling cameras' views should overlap. A robot in an overlap is seen twice, which improves its pose, and it ties those two cameras together in the calibration solve (see [Robots as links](#robots-as-links)).
- **Single view:** a single straight-down view of a tag at a known height still gives a good planar pose.
- **Target:** ≥ 2 cameras for most of the floor, not all of it. With evenly spaced ducts and 12 ft lenses, about 60% of the floor has two or more views of a 0.5 m tag, but only about 40% for a 1 m tag. This ignores blocked views.

### Layout on the ducts

- **Two cameras per duct,** each 8.7 ft (2.65 m) from its side wall, so about 9.6 ft (2.9 m) apart. The long side of the image runs **across** the field.
- **Duct positions are still to be measured.** The layout assumes all six are over the field. Evenly spread, they'd be 9 ft apart, with the outer two 4.5 ft from the end walls. It still covers 1 m tags if no gap between ducts is over about 10 ft and the outer ducts are within about 5 ft of the end walls. A wider gap needs an extra mount between ducts.
- **Blocked views:** near the edges of an image the view is up to about 45° off vertical (more in the corners), so tall robots and field elements can hide a tag. Shift cameras around tall elements where needed.
- **Vibration is the main mounting risk.** A 0.1° tilt moves a measured position by about 5–6 mm. Re-localization follows slow shifts, not constant shaking. Record a fixed tag with the air off, starting and running, on every duct used.
- **Attachment:** don't screw into the ducts. Clamp to their hangers or supports, or run a strut rail beside them, with the facility's approval. Tether every camera and Pi separately to the building structure. Keep cameras away from vents.

The first version covers half the field: three ducts, six cameras and three nodes. It starts with one duct, and measures these numbers.

### Camera nodes

Each duct has one **camera node**: a Raspberry Pi 5 midway between its two cameras. It triggers them, detects tags and sends the results to the hub.

- **Why not USB straight to the hub:** a cable from a camera to the hub machine could be around 100 ft (30 m), and an ordinary USB 2.0 cable is limited to 5 m. Past that, expect dropped frames and disconnects. Ethernet is good for 100 m.
- **USB cables:** 2–3 m each, for a run of about 5 ft (1.5 m) per camera. One continuous shielded cable with 24 AWG or thicker power wires, clamped near the camera. No passive extensions.
- **Power: PoE,** so each node needs one Ethernet cable and no power cable. The adapter (a HAT that says it fits the Pi 5, or a USB-C splitter) needs to be 802.3at (PoE+), gigabit, and supply 5 V at ≥ 4 A, ideally 5 A.
- **USB power limit:** a Pi 5 limits its USB ports to 600 mA in total unless its supply identifies as 5 A. `usb_max_current_enable=1` in `config.txt` lifts that, but only use it if the adapter really can supply the current.
- **What a node sends:** camera serial, trigger time, tag IDs and corner pixels, plus the camera's compressed video.

The hub machine does the rest: calibration, triangulation, tracking, stitching and outputs.

### Sync and triggering

There's no trigger wire between ducts. Each node triggers its own two cameras, and the nodes stay in step through their clocks.

1. **One clock:** the nodes sync over Ethernet with PTP (`linuxptp`). The Pi 5's Ethernet has hardware timestamping, and [published setups](https://austinsnerdythings.com/2025/02/18/nanosecond-accurate-ptp-server-grandmaster-and-client-tutorial-for-raspberry-pi/) report well under 1 µs between Pis. The switch doesn't need PTP support for the accuracy we need.
2. **One schedule:** every node pulses its trigger pin at the same agreed times, e.g. every 1/30 s.
3. **Stamp frames with the trigger time,** not the USB arrival time. A frame has to be matched to the right pulse, so check for dropped frames and for frames that arrive more than one period late.
4. **Group on the hub:** frames with matching trigger times are solved together.

**Accuracy needed:** at 5 m/s, a robot moves 5 mm in 1 ms. The limit is a **worst gap of 0.25 ms between any two nodes** (about 1.3 mm).

**Making the pulse:** a high-priority real-time thread on a **PREEMPT_RT kernel** sleeps until the next scheduled time, then pulses the pin.

- The real-time kernel is required. A [2024 study on the Pi 5](https://antonio.paolillo.be/publications/workshops/ecrtsOspert2024_dewit_rtlinux_slideset.pdf) measured worst-case wake-up delays under extreme load of 36.8 ms on the standard kernel and 0.124 ms with PREEMPT_RT. That's the thread waking, not the pin changing, so the whole path still has to be measured.
- The thread reads the synced clock right before and after each pulse. A late pulse's frame gets its actual time, and a very late one is dropped.
- Tag detection runs at normal priority, so it can't hold up the trigger.

**Fallback, if that isn't steady enough:** the Pi 5's own [programmable I/O](https://www.raspberrypi.com/news/piolib-a-userspace-library-for-pio-control/) (PIO) or hardware PWM generates the pulses, unaffected by CPU load. Neither knows the synced time, and the Pi's crystal drifts (50 ppm is 0.05 ms every second). So the trigger pin is wired back to an input, Linux timestamps each pulse, and the next period is nudged to match the schedule. It needs one jumper wire per Pi and no extra microcontroller.

**Wiring at each node:** one GPIO output through a small 3.3 V buffer to both cameras, with a ground wire to each, twisted with its signal wire. Arducam asks for a [0–3.3 V rising pulse of at least 2 µs](https://docs.arducam.com/UVC-Camera/Appilcation-Note/External-Trigger-Mode/OV2311-OV9281-OV9782-Global-Shutter/). We plan on about 100 µs. Follow the pin labels for the exact camera model, since some users report trouble getting trigger mode to work.

### Network switch

The nodes need six PoE+ ports. The switch is shared with the rest of GompeiField (hub, router, robot radios, laptops, future hardware), which adds up to roughly 15–22 ports.

- **Type (proposed):** 24-port gigabit, managed, PoE+ with a budget of ≥ 250 W, and 10 Gbit SFP+ uplinks. The nodes need about 120 W of that.
- **VLANs** are needed for [Field Radio](field-radio.md)'s team segments. The switch adds ports to the OpenWrt router and doesn't replace it.
- **Candidates:** TP-Link Omada SG3428XMP, or MikroTik CRS328-24P-4S+RM (about $489, harder to configure).
- **Hub link:** 1 Gbit/s should do at first, because the nodes send detections and compressed video, not raw frames. Measure it with all 12 video feeds on.
- The first version's three nodes can use any small PoE+ switch.

### Cost (December 2026)

| | Half field | Full field |
|---|---|---|
| OV9281 cameras (~$65 each) | 6: $390 | 12: $780 |
| Raspberry Pi 5, 2 GB (~$78 each) | 3: $233 | 6: $465 |
| **Total** | **~$625** | **~$1,250** |

Not included: lenses, PoE adapters, storage, cases, cables, trigger parts, mounts, the switch, the bridge cameras and the hub machine.

### Check before ordering everything

1. **One node, two cameras:** external trigger mode works at 30 fps without dropped frames.
2. **One duct:** vibration with the air on and off, and detection at the image edges, in the overlap and on a moving tag.
3. **Power:** a few hours of streaming and detecting on the PoE adapter, with `vcgencmd get_throttled` still at `0x0`.
4. **Two nodes, full load, one hour:** compare their trigger pins on a logic analyzer. Worst gap under 0.25 ms.
5. **Whole chain:** cameras on both nodes watch one fast-blinking LED and catch the same blinks.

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
- **The plate:** a printable plate design, with mounting notes, is part of the first version.

### Compute

- **Tag detection runs on the camera nodes.** PhotonVision rates a 2 GB Pi 5 for [two 1280×800 AprilTag streams at 30 fps](https://docs.photonvision.org/en/v2026.1.0-rc1/docs/quick-start/common-setups.html). That only just meets the 30 Hz goal, so measure it with our detector, the trigger thread and video forwarding all running.
- **The hub machine** runs calibration, triangulation, tracking, stitching and video encoding.
- The ML fallback runs on the hub, from the nodes' video. It wants a GPU (NVIDIA through ONNX Runtime/TensorRT on Ubuntu, DirectML on Windows) or a lower frame rate on the CPU.
- The nodes run Linux whatever the hub runs, so the hub can still be Windows or Ubuntu.

### Open questions

- **Colour:** the OV9281 is monochrome, so the stitched view is greyscale and the ML fallback can't read bumper colour (alliance). Options: a few colour cameras, or taking the alliance from the field config once the team number is known. Decide before building the ML fallback.
- **Clock source:** which machine is the PTP master (one of the nodes, or an Ubuntu hub), and how a hub that isn't on PTP, such as a Windows one, maps node time to NT4 server time.
- **Bridge cameras:** model, lens and position, and which nodes they connect to.
- **Node software:** how it's installed, updated and monitored from the hub, and how node traffic is authenticated.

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

**We use GTSAM** ([D7](../decisions/D7-field-solve-gtsam.md)). A [trial](gtsam-trial.md) passed on Linux with our Eigen. Ceres is the fallback if it doesn't build on Windows (MSVC). [The field solve](field-solve.md) covers how it's put together.

## Pipeline

```
 trigger ─▶ capture (per camera, on its node, stamped with the trigger time)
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

- **Nodes detect, the hub solves.** Capture and AprilTag detection run on the [camera nodes](#camera-nodes). Everything after the detected corners runs on the hub.
- **Two poses, 2D and 3D, both measured.** Every robot is solved twice from the same tag corners:
  - **2D** (`pose2d`): SE(2), assuming the robot is flat on the floor with its tags at known heights. It's the better-conditioned solve, so it's the reference for x, y and heading, and the accuracy targets apply to it.
  - **3D** (`pose`): a full 6-DoF solve with no flat-floor assumption. Its z, roll and pitch are measured, not filled in from the tag mounts, so its covariance shows how good the 3D pose really is, and tipping or climbing shows up.
- **3D is weak from one straight-down camera.** Tilting a flat tag seen from right above barely changes its image, so roll and pitch are poorly known and can flip sign. Overlapping views, bridge cameras, or robot tags at different heights or angles improve it. The 3D covariance has to reflect this. Measure 3D accuracy before setting any target for it.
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

**Recommendation:** use **H.264 over WebSocket with WebCodecs** as the main format. It has low bandwidth, low latency, exact capture timestamps per frame (which the tab needs to line up with the log timeline), and a simple server. Add **MJPEG** as the fallback format every stream can also offer. That keeps the tab compatible with WPILib CameraServer and with machines whose decoders fail. Hold WebRTC for later: if testing shows that WiFi congestion makes the WebSocket stream unusable, its congestion control is worth the added complexity.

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
| Ducts vibrate when the air is running | Test each duct before using it. Mount to hangers or a separate rail, not the duct wall |
| A gap between ducts is too wide for tall robots | Measure the duct positions first. Add a mount between ducts where needed |
| The OV9281's external trigger mode doesn't work reliably | Test one node before ordering all the cameras |
| Nodes' triggers drift apart, or fire late under load | Synced clocks, a real-time kernel and recorded pulse times. PIO or hardware PWM as the fallback |
| A node fails | It takes out one duct's two cameras, not the rig. Keep a spare node ready |
| Teams won't put tags on robots, or can't fit one on top | The ML fallback, plus a cheap printable top-plate design that fits common frame layouts |
| Cameras get bumped during the day | Live re-localization fixes small moves by itself. Large ones mark the camera `degraded`, and its measurements stay out of tracking |
| A ceiling camera over the middle sees no marks | Marks on central field elements; robots as links through overlaps; the gap is documented (a bump shows up when the next robot passes) |
| A bridge camera is lost or bumped, and the frame drifts | At least two bridge cameras, on different sides. The map stays put while one is re-placed from the other and the marks |
| Marks get knocked off or moved | Each mark is checked by several cameras. A moved mark is followed or reported, and a missing one just drops out |
| Automatic re-localization hides a real problem, or settles on a wrong pose | Limits on how far it may move on its own, a fit-quality gate, a new calibration version for every change, and the event shown on the dashboard |
| A camera has too little to re-localize from | Coverage planning puts marks in as many views as possible, and robots link the rest. Below that, the camera is `degraded`, not guessed |
| The practice field doesn't match the season layout | The field solve treats the layout as a prior, reports tags that are off, and exports the as-built map for robot code |
| Windows timestamps too loose | Frames are stamped on the nodes, so a Windows hub doesn't affect sync between cameras. It still has to map node time to NT4 time well enough |
| A Pi 5 can't keep up with two cameras at 30 fps | Measure early. Decimate the image, crop to regions of interest around tracks, or use one camera per node |
