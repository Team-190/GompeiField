# GompeiField: design docs plan

> This is the plan these docs were written from, kept as a record. Where it differs from the other docs under `docs/`, those docs win.

## Context
GompeiField is a new FRC field toolsuite from Team 190: tools that make a field easier to use, all run and managed the same way by one central hub that others can extend with their own tools. The first two tools are:
1. **Ground Truth**: outside-in multi-camera tracking that localizes robots on the field and streams poses and a stitched video feed that AdvantageScope can view in a new live-video tab.
2. **Field Radio**: a field network where laptops and phones get internet over WiFi while staying connected to the robot.

Decisions so far: tools run as **separate processes** under a supervising hub; robot ID uses **AprilTags on robots first, with ML detection as the fallback**; the hub runs on an **x86 mini PC or laptop under Windows or Ubuntu 26.04 LTS**. Development happens mainly on **NixOS**, using a devShell flake that lives **outside this repo**, elsewhere on the dev machine; the radio design is **a VH-109 V2 (Vivid-Hosting firmware) for robot links, plus an OpenWrt router for the people SSID, routing and uplink**; the AdvantageScope tab is **generic, so it can go upstream**. This pass produces **design docs only, no code**.

## Where
A new repo, `GompeiField`, alongside the other Team 190 repos (GompeiVision, GompeiLib). Its docs follow GompeiVision's style: a plain README with a status banner, then deep dives under `docs/`. Each roadmap stage has its own doc under `docs/stages/`.

## Files to write
- `README.md`: what GompeiField is, status (pre-alpha, planning), the tool list, and a doc map.
- `docs/ARCHITECTURE.md`: the hub (`gompeifieldd`)
  - Supervisor: cross-platform. The hub starts, stops and restarts tool processes itself, not through systemd units, and runs health checks. It captures each tool's stdout/stderr into its own log store and shows it in the UI. The hub installs as a systemd service on Ubuntu and as a Windows Service on Windows.
  - Platform layer: a short list of the OS-specific pieces (process control, time sync, mDNS, camera access, service install) behind one interface, with notes for Windows and Linux on each.
  - Registry and discovery: mDNS `_gompeifield._tcp`. One HTTP/JSON + WebSocket control API with an OpenAPI spec, so tools can be written in any language.
  - Data plane: the hub runs an NT4 server, and each tool publishes under `/GompeiField/<tool>/…`. AdvantageScope and robot code connect to it unchanged. Large media (video) goes over side channels that NT4 topics advertise.
  - Shared services: field config (field layout, tag map, team list, match state), time sync (required for camera timestamps: chrony/linuxptp on Ubuntu; Windows time sync is weaker, so note its limits and the fallback of hardware triggers or timestamps from the camera), a recording/log bundle, auth for the web UI.
  - Web dashboard: one page per tool, built from each tool's manifest (status, config form, actions).
  - Packaging and distribution: a `.deb` (or apt repo) for Ubuntu and an MSI/installer for Windows. Tools ship as bundles the hub can install. A manifest says which platforms each tool supports.
  - Development: the repo has no `flake.nix`. Toolchain and dependency versions (compilers, ntcore/WPILib, OpenCV, GStreamer/FFmpeg, Python) are pinned in a plain `versions.json` (like GompeiVision's). Native setup scripts and the external devShell flake both follow that file. NixOS is for development only, not a deploy target.
- `docs/TOOL-SDK.md`: the extension contract
  - Manifest `gompeifield-tool.toml`: id, version, entrypoint, required hardware and permissions, config JSON Schema, NT topics, UI panels, dependencies on other tools.
  - Lifecycle: register → configure → run → health → shutdown. Error reporting conventions. Shutdown works the same on Windows and Linux (no reliance on POSIX signals alone).
  - Thin SDKs, C++ (ntcore) and Python, plus a "hello field" example tool.
- `docs/tools/ground-truth.md`
  - Camera rig: global-shutter cameras around the field, overlapping FOVs, hardware trigger or PTP-timestamped frames.
  - Calibration: intrinsics per camera. Most cameras are on the ceiling pointing straight down, and don't see the wall tags. Upward tags, mainly on field elements (walls optional), which also go into the exported field layout, a few tilted "bridge" cameras that see wall tags and those marks together, and robots seen by two cameras at once tie everything into one TagSLAM-style solve, with the season layout as a prior. It is kept up to date while running: small camera bumps are corrected automatically, large ones need a person (revised 2026-12-25).
  - Pipeline: detection per camera → multi-view triangulation and fusion → tracking per robot (EKF plus data association) → assigning a team number to each track.
  - ID strategy: robot-mounted 36h11 tags (a family or ID range kept separate from the field tags) when present. Otherwise ML detection plus bumper color and number OCR, with tracks kept across occlusion.
  - Outputs: NT4 `Pose3d[]` for all robots, and per robot a measured 2D and 3D pose, each with its covariance, plus velocity, team number and timestamp, so the existing 3D/Field tabs work at once. Plus a stitched top-down video and the raw per-camera feeds.
  - Video transport comparison: MJPEG/HTTP, H.264 over WebSocket decoded with WebCodecs, and WebRTC, compared on latency, bandwidth, Electron support, CameraServer compatibility and complexity. The doc makes a recommendation; the expected answer is H.264+WebCodecs as the primary path, with MJPEG as a fallback that works with CameraServer.
  - Accuracy targets and how they are validated: a surveyed test robot, and comparison against robot odometry logs.
- `docs/tools/field-radio.md`
  - V2 facts (source: [WCP product page](https://wcproducts.com/products/frc-radio-v2)): Robot Radio V2 (WCP-2212) "can also act as an access point". It has two radios at once: **2.4 GHz (AP or robot)** plus **one of 5 GHz or 6 GHz (AP or robot)**. **6 GHz AP mode needs wall power**, and WCP sells a PoE wall adapter and injector for this. Every port is gigabit, input is 4.5–60 VDC, the ROBOT port takes 802.3at PoE in, and AUX1/2 supply 802.3at PoE out when the radio runs on 12 VDC. The VH-113 still works with V2.
  - Constraint (from team research; still to be confirmed with a cited source): the V2 runs only Vivid-Hosting firmware (it can be updated, but not replaced) and has no native internet uplink. So the V2 is used only as a stock FRC robot-link AP, and all routing lives on a separate OpenWrt router.
  - Topology: V2 + OpenWrt router.
    - **V2 (wall-powered, AP mode, Vivid-Hosting firmware):** carries robot links on 6 GHz (the same path as at competition), or on 5 GHz as an alternative. Its 2.4 GHz side is off or unused. Its Ethernet goes into a LAN port on the router.
    - **OpenWrt router:** serves the people SSID on its own radios. It runs DHCP/DNS for clients and routes to robot `10.TE.AM.x` subnets through the V2. It NATs to the uplink, which can be WAN Ethernet or WiFi client mode (e.g. travelmate for venue WiFi or a phone hotspot). Firewall zones keep robot traffic local, block the internet from reaching robots, and give clients both the robot and the internet.
    - **Hub machine:** plugs into the router LAN like any other client and does **no routing itself**. This drops the Windows-vs-Linux NAT problem entirely.
  - Hub integration: the Field Radio tool manages the OpenWrt router through its APIs (ubus/rpcd JSON-RPC over HTTPS, or UCI over SSH). It applies a declarative config (SSIDs, team subnets, uplink choice), shows link health, client list and bandwidth, and backs up and restores router config. For the V2 it can only monitor (ping, link status) and point users to the official config utility. The doc names a reference router (a well-supported OpenWrt device with 2.4/5 GHz and spare ports) and lists the OpenWrt packages needed.
  - Open questions to check against Vivid's docs and real hardware: Can one AP-mode V2 serve several robots, or is it 1:1 per team, meaning one V2 per robot (all on the router's switch) or a VH-113 for a full field? Which address and subnet does the AP-mode V2 expect upstream, and does it pass routed traffic from the router's other subnets? Does the V2 expose any read-only status the tool can poll?
  - Scope note: for labs, practice fields and offseason events. Event rules limit private WiFi at official competitions.
- `docs/advantagescope-live-video.md`: a generic "Live Video" tab, written for an upstream PR
  - Sources: any NT4 topic that advertises a stream (type, URL, codec) through a small spec that GompeiField follows, plus manual URLs and WPILib CameraServer streams.
  - Shows multiple feeds, keeps timestamps aligned with the timeline, and can optionally draw NT4 poses on a calibrated view.
  - Outline of an RFC and a note on how to open the discussion with the Mechanical Advantage maintainers before writing code.
- `docs/TESTING-AND-CI.md`: how we know things work
  - CI on GitHub Actions. Every PR runs a matrix of **Ubuntu 26.04 + Windows** using native toolchains from `versions.json`, so CI tests the real deploy platforms. Jobs: lint/format, build, unit, integration, packaging (build the `.deb` and installer, then install and smoke-test them on a clean runner).
  - Unit tests per component: hub (supervisor state machine, registry, manifest/config schema validation, API handlers), SDKs (C++ GoogleTest, Python pytest), Ground Truth math (calibration, triangulation, EKF, data association, ID assignment), Field Radio (OpenWrt UCI/firewall config generation from the declarative field config), and the AdvantageScope tab's stream-spec parsing.
  - Contract tests: every tool manifest validates against the schema. The API matches its OpenAPI spec. NT4 topic names and types match what the manifests declare.
  - Integration tests: start the real hub with the hello tool and mock tools, then check registration, restart after a crash, config updates, NT4 output seen by an NT4 client, and clean shutdown on both OSes.
    - Ground Truth: replay synthetic multi-camera scenes and recorded datasets with known robot poses through the full pipeline. Fail CI if accuracy or latency gets worse than set thresholds.
    - Field Radio: boot an x86 OpenWrt image in QEMU on the Linux runner, wired to network namespaces that mimic the robot (behind a fake V2 bridge), a client and the uplink. Have the tool apply its config through the real ubus/UCI API, then check that the client reaches the internet and the robot and that the robot can't be reached from the uplink. Unit tests cover UCI config generation against golden files.
    - Live Video tab: run the Electron/Playwright tests against a mock MJPEG/H.264 source.
  - Hardware-in-the-loop (optional, later): a self-hosted runner with real cameras, a V2 radio and the reference OpenWrt router, run nightly or on demand, never needed to merge.
  - Rules for merging: required checks, coverage reports, and test fixtures/datasets stored with Git LFS.
- `docs/ROADMAP.md`: stages. (0) hub + SDK + hello tool + the CI skeleton (matrix, unit, integration harness) from day one; (1) Ground Truth with tags only on a half field; (2) the ML fallback and the AdvantageScope tab PR; (3) Field Radio (first planned as stage 1, moved after the camera stages on 2026-12-24); (4) third-party tools (ideas: field timer/match control, DS status board, tag-map survey).

## Verification
- Every doc exists and the README links to all of them. Check the links with a markdown link checker, or at least `grep` for broken relative links.
- Each tool doc fills in every manifest field the SDK doc defines, which shows the extension contract covers both real tools.
- Every component in ARCHITECTURE/tool docs has its unit and integration tests listed in TESTING-AND-CI.md, so there are no untested parts.
- Every OS-specific piece in the docs names its Windows and Ubuntu approach, and none assumes NixOS at runtime.
- Radio claims about the VH-109 V2 are marked verified (with a source link) or open question. Nothing is presented as fact without a source.
