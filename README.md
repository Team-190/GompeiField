# GompeiField

**A toolsuite for running and using an FRC field, built by Team 190, Gompei and the H.E.R.D.**

> **Status:** pre-alpha. Stage 0 is in progress: the hub, both SDKs, `hello-field`, the dashboard app and the Linux packages work and are tested on Linux. The Windows side (build, service, MSIs) is written but hasn't run yet. See the [roadmap](docs/ROADMAP.md).

## What GompeiField is

A practice field or offseason field has many problems no one solves well: you can't see where robots really are, laptops lose the internet when they join the robot network, and every helpful script runs a different way on a different laptop. GompeiField puts those tools on one machine and runs them through one hub:

- **One hub, many tools.** `gompeifieldd` starts, watches and restarts every tool, gives them shared field config and time, and shows them all in one dashboard app on the field laptops.
- **Same interface for every tool.** Each tool is a separate process with a manifest. It registers with the hub, publishes over NetworkTables 4 (NT4), and gets a dashboard page for free. AdvantageScope and robot code connect to the hub's NT4 server like they connect to a robot.
- **Extendable.** Anyone can write a tool in any language against the [Tool SDK](docs/TOOL-SDK.md) contract.

## First tools

| Tool | What it does | Doc |
|---|---|---|
| **Ground Truth** | Outside-in tracking. Cameras around the field, with stitched views, find every robot and publish its field pose and a live video feed. | [docs/tools/ground-truth.md](docs/tools/ground-truth.md) |
| **Field Radio** | A field network built from a VH-109 V2 radio plus an OpenWrt router, so laptops and phones can reach the robot and the internet at once. | [docs/tools/field-radio.md](docs/tools/field-radio.md) |

Alongside these, we plan an upstream contribution to AdvantageScope: a generic **Live Video** tab that can show Ground Truth's feed (or any other live camera stream). See [docs/advantagescope-live-video.md](docs/advantagescope-live-video.md).

## Platforms

- **Runs on:** Windows and Ubuntu 26.04 LTS, on an x86 mini PC or laptop.
- **Developed on:** mostly NixOS, using a devShell flake kept outside this repo. Dependency versions are pinned in `versions.json` (added in Stage 0), which both that flake and CI follow.

## Scope note

GompeiField is for labs, practice fields and offseason events. At official FRC events, the field network and its rules belong to *FIRST*. Running your own WiFi there is restricted, so don't use Field Radio at official events.

## Install

Packages for Ubuntu 26.04 (`.deb`) and Windows (MSI), one for the hub and one for the dashboard; see [packaging/README.md](packaging/README.md). On the hub machine:

```bash
sudo apt install ./gompeifield-hub_*.deb
```

```bash
sudo gompeifieldd set-password
```

```bash
gompeifield status
```

The hub runs as the `gompeifieldd` service. Its settings are in `/etc/gompeifield/gompeifieldd.toml`. Field laptops install `gompeifield-dashboard`.

## Build and run

Needs the toolchain in `versions.json`, plus OpenSSL 3 (`scripts/setup-ubuntu.sh` or `scripts/setup-windows.ps1` install it). Dependencies, WPILib included, are downloaded by CMake.

```bash
cmake --preset linux-debug && cmake --build --preset linux-debug && ctest --preset linux-debug
```

The Python SDK tests and the Python `hello-field` need a Python environment with pyntcore. Without one CMake skips them with a warning:

```bash
scripts/setup-python.sh
```

```bash
echo 'a-field-password' | build/linux-debug/hub/gompeifieldd set-password --data-dir gompeifield-data
```

```bash
build/linux-debug/hub/gompeifieldd run --tools-dir tools --data-dir gompeifield-data
```

### Dashboard

A Flutter desktop app in [`dashboard/`](dashboard/README.md), for Linux and Windows. It needs Flutter (version in `versions.json`):

```bash
cd dashboard && flutter run -d linux
```

Connect to `localhost` (or pick the hub from the list it finds over mDNS) and trust the fingerprint it shows. `ctest` runs the dashboard's tests too when `flutter` is on `PATH`, including an end-to-end run against a real hub (headless under `xvfb-run`).

### The hub

The control API is HTTPS on port 5800, with a self-signed certificate made on first start (`curl --cacert gompeifield-data/tls/cert.pem https://localhost:5800/api/v1/tools`; `gompeifieldd tls-fingerprint --data-dir gompeifield-data` prints its fingerprint). NT4 is on 5810. `gompeifieldd --help` lists the options. To run the example tool, point `--tools-dir` at a built copy: `build/linux-debug/tools/cpp` (C++) or `build/linux-debug/tools/python` (Python).

## Docs

| Doc | Covers |
|---|---|
| [Architecture](docs/ARCHITECTURE.md) | The hub: supervisor, registry, API, NT4 data plane, shared services, packaging |
| [Tool SDK](docs/TOOL-SDK.md) | The extension contract: manifest, lifecycle, SDKs, example tool |
| [Ground Truth](docs/tools/ground-truth.md) | Camera tracking tool |
| [Field Radio](docs/tools/field-radio.md) | Field network tool |
| [AdvantageScope Live Video tab](docs/advantagescope-live-video.md) | Generic live video tab, for an upstream PR |
| [Testing and CI](docs/TESTING-AND-CI.md) | Unit, contract, integration and hardware testing; CI matrix |
| [Roadmap](docs/ROADMAP.md) | Stages, and a link to each stage's doc |
| [Decisions](docs/decisions/README.md) | Settled design decisions (D1–D5) |
| [Design plan](docs/DESIGN-PLAN.md) | The plan these docs were written from |
