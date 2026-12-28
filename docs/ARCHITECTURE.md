# GompeiField architecture

> **Status:** design draft, with the Stage 0 foundation in progress. Hub decisions D1–D5 are settled; see [Decisions](#decisions).

## Goals

1. **Every tool runs the same way.** One hub starts, configures, watches and shows every tool. Tools don't have their own installers, launch scripts or dashboards.
2. **Anyone can add a tool.** The contract is a manifest plus a small API, so a tool can be written in any language. It runs as a separate process, so a bad tool can't take down the others.
3. **FRC-native data.** Results go out over NetworkTables 4 (NT4) using WPILib struct types. AdvantageScope, Glass, OutlineViewer and robot code can use them with no new client.
4. **Runs where teams already are.** Windows or Ubuntu 26.04 LTS, on a mini PC or a laptop.

Non-goals: replacing the official FRC Field Management System (FMS), running at official events, or managing robots' own configuration.

## Overview

```
                     ┌──────────────────────── gompeifieldd (hub) ────────────────────────┐
  dashboard app ───▶ │  Control API (HTTPS: HTTP/JSON + WebSocket, OpenAPI) ─────────┐     │
                     │                    │                                          │     │
                     │  Supervisor ── Registry ── Config store ── Log store ── Recorder │
                     │      │                                                        │     │
                     │  Platform layer (process, service, time, mDNS, cameras)       │     │
                     │                                                               │     │
  AdvantageScope ──▶ │  NT4 server (/GompeiField/...) ◀──────────────────────────────┘     │
  dashboard app ───▶ │    (the app subscribes here for its panels)                         │
  robot code     ──▶ └──────┬───────────────────────────┬─────────────────────────────────┘
                            │ spawns + supervises        │ spawns + supervises
                     ┌──────▼──────┐              ┌──────▼──────┐
                     │ groundtruth │              │ fieldradio  │   … third-party tools
                     │  (process)  │              │  (process)  │
                     └─────────────┘              └─────────────┘
                     NT4 client + Control API client (via the SDK)
                     + media side channels (video streams advertised over NT4)
```

A tool can also have its own hardware on the network. Ground Truth's [camera nodes](tools/ground-truth.md#camera-nodes) are Raspberry Pi 5s that capture frames, detect tags and send the results to the `groundtruth` process. The hub supervises that process, not the nodes. How node software is installed, updated and authenticated is still [open](tools/ground-truth.md#open-questions).

## The hub: `gompeifieldd`

One long-running process, installed as a system service:

| OS | Service type | Install path (proposed) |
|---|---|---|
| Ubuntu 26.04 | systemd unit `gompeifieldd.service` | `/opt/gompeifield`, data in `/var/lib/gompeifield` |
| Windows | Windows Service `GompeiField` | `%ProgramFiles%\GompeiField`, data in `%ProgramData%\GompeiField` |

**Language:** C++20 with CMake, linking WPILib's `ntcore` and `wpiutil` ([D1](decisions/D1-hub-language.md)).

### Supervisor

The supervisor manages tool processes itself, the same way on both OSes. It does not generate systemd units or Windows services per tool.

- **States:** `stopped` (installed, not running) `→ starting → registering → running ⇄ degraded → stopping → stopped`, plus `crashed`, `config-error` (exit code 78, waits for a config change) and `disabled`. These names match `ToolState` in [`api/openapi.yaml`](../api/openapi.yaml). The state machine lives in one module and is unit tested on its own (see [Testing and CI](TESTING-AND-CI.md)).
- **Start:** launches the manifest's `entrypoint` with a clean environment plus the [hub variables](TOOL-SDK.md#environment). Working directory is the tool's data dir.
- **Registration deadline:** a tool that doesn't register within `startup_timeout` (default 15 s) is killed and marked `crashed`.
- **Health:** tools send a heartbeat over the control WebSocket (default every 1 s). If three are missed the tool is `degraded`. If ten are missed it is restarted.
- **Restart policy:** exponential backoff (1 s → 60 s max). After 5 crashes in 5 minutes the tool is `disabled` until a person re-enables it from the dashboard.
- **Stop:** the hub sends a `shutdown` message over the control channel and waits `shutdown_timeout` (default 5 s). Then it ends the process: Job Object termination on Windows, SIGTERM then SIGKILL to the process group on Linux. A graceful stop never depends on POSIX signals alone.
- **Process grouping:** each tool runs in a Windows Job Object or a Linux process group or cgroup, so child processes (e.g. GStreamer pipelines) die with the tool.
- **Dependency order:** tools start in the order of the `depends_on` graph from the manifests. A cycle is a load-time error.

### Registry

The registry holds every installed tool's manifest, its state, its endpoints (published NT topics, media streams, UI panels), and its validated config. It is the single source of truth that the dashboard and the API read.

### Control API

HTTP/JSON plus one WebSocket per client, described by an OpenAPI 3.1 spec in `api/openapi.yaml` (Stage 0). The spec is the contract: CI checks the server against it, and the SDKs are written against it.

| Endpoint | Use |
|---|---|
| `GET /api/v1/hub` | Hub version, field config summary, time sync status |
| `GET /api/v1/tools` | All tools with state |
| `GET/PUT /api/v1/tools/{id}/config` | Read or update a tool's config. `PUT` is validated against the tool's JSON Schema before it reaches the tool |
| `GET /api/v1/tools/{id}/config/schema`, `GET /api/v1/field/schema` | The JSON Schemas the dashboard builds its forms from |
| `GET/POST/DELETE /api/v1/session` | Session state, log in with the field password, log out |
| `POST /api/v1/tools/{id}/{start,stop,restart,enable,disable}` | Lifecycle actions |
| `POST /api/v1/tools/{id}/actions/{action}` | Tool-defined actions declared in the manifest (e.g. `calibrate`, `apply-network`) |
| `GET /api/v1/tools/{id}/logs?since=` | Log lines from the log store |
| `GET/PUT /api/v1/field` | Shared field config |
| `WS /api/v1/ws` | Events (state changes, logs, config changes). For tools: registration, heartbeat, action calls, shutdown |

Errors use RFC 9457 problem+json, so every SDK handles them the same way.

### NT4 data plane

The hub runs the one NT4 server on the field network (default port 5810), using `ntcore`.

- Each tool publishes under `/GompeiField/<tool-id>/…` and must declare its topics in its manifest. The contract tests check that the declared and published topics match.
- The hub publishes `/GompeiField/hub/…`: tool states, field config version, and server time.
- Poses, transforms and similar values use WPILib struct types (`Pose2d`, `Pose3d`, struct arrays) so AdvantageScope's 2D/3D field tabs work with no changes.
- Robot code can connect to the hub's server as a client. A practice robot can also subscribe to `/GompeiField/groundtruth/…` and log ground truth next to its own odometry.

### Media side channels

NT4 isn't made for video. Tools serve media themselves, over HTTP or WebSocket, and advertise each stream on NT4 under `/GompeiField/<tool-id>/streams/<name>` using the [stream advertisement spec](advantagescope-live-video.md#stream-advertisement-spec). The hub's dashboard and the AdvantageScope Live Video tab both discover streams that way. The hub doesn't proxy media by default, which keeps it off the video path.

## Shared services

### Field config

There is one versioned field config, edited from the dashboard and served to every tool:

- Field layout: season, field dimensions, and the AprilTag layout (WPILib `AprilTagFieldLayout` JSON, either built in or a surveyed custom one).
- Teams: the team numbers present, plus per-team info tools may use (robot tag IDs for Ground Truth, robot subnets for Field Radio).
- Match state (optional, later): practice-match timer, so tools can tag their data with match phases.

Tools get the config at registration and receive `field.changed` events afterwards.

### Time

Ground Truth needs every camera frame time on one clock, and robot logs need to line up with it. The hub publishes its server time on NT4, and NT4 already syncs client time to the server's.

| OS | Time sync approach |
|---|---|
| Ubuntu | `chrony` disciplines the clock. `linuxptp` is needed if the hub joins the camera nodes' PTP clock (Stage 1) |
| Windows | Windows Time is good to milliseconds at best. That doesn't affect sync between cameras, but it can limit how well camera times line up with robot logs, so the dashboard shows an estimated sync quality |
| Camera nodes (Linux) | PTP between the nodes over Ethernet, with hardware timestamps. Each node triggers its own cameras on a shared schedule and stamps frames with the trigger time |

Sync between cameras depends only on the nodes, whatever OS the hub runs (see [Sync and triggering](tools/ground-truth.md#sync-and-triggering)). Two things are still open: which machine is the PTP master, and how node time is mapped to NT4 server time when the hub isn't on PTP.

The [platform layer](#platform-layer) reports sync quality, and tools can read it to set their uncertainty.

### Logs and recording

- **Log store:** the hub captures each tool's stdout/stderr plus structured log events from the SDK. It keeps them in a ring of files per tool and makes them searchable from the dashboard and the API.
- **Recorder:** the hub can record every `/GompeiField/…` NT topic to a WPILOG file with WPILib `DataLog`. AdvantageScope opens those files directly. Tools can add their own artifacts (e.g. video segments) to a session bundle.

### Auth

- Writes (lifecycle, config, field, actions, recording) need a dashboard session from the field password. Reads are open to anyone on the field network. The password is set with `gompeifieldd set-password` (stdin) and stored as PBKDF2-HMAC-SHA256 in `<data-dir>/auth.json`; with no password set, the hub is read-only.
- Tools authenticate to the hub with a per-launch token passed in their environment.
- The control API is HTTPS with a self-signed certificate per install, made on first start in `<data-dir>/tls/` and never replaced. Clients can pin its SHA-256 fingerprint (`GET /api/v1/hub`, `gompeifieldd tls-fingerprint`, mDNS TXT `fp`); tools verify it through `GOMPEIFIELD_HUB_CA`. See [D2](decisions/D2-control-api-transport.md). NT4 traffic is not encrypted.

### Discovery

The hub advertises `_gompeifield._tcp` over mDNS, with the API port, NT4 port and hub version in the TXT records, so clients can find it with no fixed IP. Field Radio also reserves a fixed address for the hub on the OpenWrt router (see [Field Radio](tools/field-radio.md)).

## Dashboard

A Flutter desktop app (Dart) for Windows and Linux, installed on the laptops that run the field ([D4](decisions/D4-dashboard-stack.md)). It finds the hub over mDNS or by address, pins the hub's certificate fingerprint, and talks to it only through the control API, the event stream and NT4. Each tool gets a page built from its manifest:

- status, state history and logs
- a config form generated from the tool's JSON Schema
- buttons for the actions it declares
- optional panels the manifest declares as a list of widgets (value readouts, booleans, graphs, a field view for poses, action buttons), each bound to one of the tool's NT topics or actions. Tools ship no UI code, so the hub checks panels at install like the rest of the manifest.

The field config has its own page, also a form generated from its schema.

## Platform layer

OS-specific code sits behind one interface in the hub (and in the SDKs where tools need it). Each piece has a Windows and an Ubuntu implementation:

| Concern | Ubuntu 26.04 | Windows |
|---|---|---|
| Process control and grouping | `fork`/`exec` into a new process group with `PR_SET_PDEATHSIG`; cgroup v2 when the service is systemd-managed | `CreateProcess` + a Job Object per tool (`KILL_ON_JOB_CLOSE`) |
| Service install | systemd unit | Windows Service (SCM) |
| Graceful stop | Control-channel `shutdown`, then SIGTERM / SIGKILL | Control-channel `shutdown`, then Job Object terminate |
| Time sync status | `chronyc tracking` / PTP status (hub core reports only the source; the error estimate comes in Stage 1) | `w32tm /query` plus our own estimate |
| mDNS | Avahi (system) | Windows' built-in DNS-SD APIs (`DnsServiceRegister`) |
| Cameras plugged into the hub (bench tests; the Ground Truth rig captures on its camera nodes, with V4L2) | V4L2, GStreamer | Media Foundation, GStreamer |
| Firewall rules for the hub's own ports | `ufw` / nftables, from the installer | Windows Defender Firewall rules, from the installer |

**Known gap (Linux, outside systemd):** if the hub is killed with SIGKILL, its tools die with it (`PR_SET_PDEATHSIG`), but processes a tool started itself are left running, because the death signal only reaches direct children. Under the systemd unit (packaging), `KillMode=control-group` ends the whole cgroup. A clean stop, a crash or a tool kill always ends the whole process group. On Windows the Job Object covers every case.

Network routing is **not** in the platform layer. Field Radio puts routing and NAT on an OpenWrt router, so neither OS has to route.

## Packaging and distribution

- **Hub and dashboard packages:** for Ubuntu 26.04, `gompeifield-hub` and `gompeifield-dashboard` `.deb`s (later an apt repo); for Windows, an MSI of each. The hub package installs `gompeifieldd` as a service (a systemd unit with `Type=notify`, or a Windows service), the `gompeifield` CLI and the first-party tools. The dashboard is its own package so field laptops can take it alone. Layout, service details and smoke tests: [`packaging/README.md`](../packaging/README.md).
- **Hub config file:** an installed hub reads `gompeifieldd.toml` (`/etc/gompeifield/` on Linux, `etc\` in the install dir on Windows; `gompeifieldd run --config`). It sets the `run` options, including several tools dirs: the packaged tools, then the operator's own `local-tools`.
- **Tool bundles** ([D6](decisions/D6-tool-bundles.md)): a tool ships as a `.gftool` archive (zip) holding its manifest, its binaries for each platform it lists (or its script, for `run.runtime = "python"`), and its assets. The hub installs bundles over the API (`POST /api/v1/tools`), from the dashboard or the CLI (`gompeifield tool install <bundle>`). It checks everything before changing anything: safe entry names, sizes, the manifest, an entrypoint for every listed platform, and the config files. Each version is unpacked into its own folder under `<data_dir>/bundles/<id>/`, and the hub keeps the current and the previous one. An installed bundle overrides a tools-dir copy of the same tool; removing it brings that copy back. After an upgrade the new version is on probation: if it crashes, exits with 78 or never registers in that time, the hub rolls it back itself. Rollback by hand: `gompeifield tool rollback <id>` or the dashboard.
- **Python runtime:** the hub package ships one Python for tools with `run.runtime = "python"`, with the Python SDK, pyntcore and websockets on its path (the distribution's `python3` on Ubuntu, the embeddable build on Windows). The hub runs such a tool as `python -u <entrypoint>`, with its `lib/` and the SDK on `PYTHONPATH`. Options: `python` and `python_path` in the hub config, or `--python` and `--python-path`.
- **Platform support:** the manifest's `platforms` list (`linux-x86_64`, `windows-x86_64`) says where a tool runs. The hub refuses to enable a tool on a platform it doesn't list.

## Development setup

- This repo has **no `flake.nix`**. Development happens mostly on NixOS, using a devShell flake kept elsewhere on the developer's machine.
- `versions.json` (Stage 0) pins every toolchain and dependency version: compilers, CMake, WPILib (`ntcore`, `wpiutil`), OpenCV, GStreamer and FFmpeg, Python, Flutter (the dashboard). The external devShell flake, the native setup scripts (`scripts/setup-ubuntu.sh`, `scripts/setup-windows.ps1`) and CI all read it, so there is one list of versions.
- NixOS is only a development host. It is never a target, and nothing in the runtime may assume Nix paths.

## Failure handling

| Failure | Behavior |
|---|---|
| A tool crashes | It restarts with backoff. Its NT topics are unpublished and the dashboard shows the crash and its last logs. Other tools are not affected |
| A tool hangs | Missed heartbeats → `degraded` → restart |
| The hub crashes | The OS service manager restarts it. Tool processes in the hub's job or group die with it and are restarted cleanly. Tools never outlive the hub |
| Bad config | Rejected at `PUT` by JSON Schema validation, so the tool never sees it |
| Bad tool upgrade | Checked before anything changes (422 with what's wrong). If the new version then crashes, exits with 78 or never registers during its probation, the hub rolls back to the previous version folder (or the tools-dir copy) on its own |

## Decisions

Settled 2026-12-24. Each has a short record in [`decisions/`](decisions/README.md).

| # | Decision | Record |
|---|---|---|
| D1 | Hub language: C++20 + `ntcore` | [D1](decisions/D1-hub-language.md) |
| D2 | Control API: HTTP/JSON + WebSocket, described by OpenAPI | [D2](decisions/D2-control-api-transport.md) |
| D3 | Tool manifest format: TOML (`gompeifield-tool.toml`) | [D3](decisions/D3-manifest-format.md) |
| D4 | Dashboard: Flutter desktop app (Dart); tool panels are declarative | [D4](decisions/D4-dashboard-stack.md) |
| D5 | Default auth: field password for writes, open reads | [D5](decisions/D5-default-auth.md) |
| D6 | Tool bundles: the hub ships one Python, an installed bundle overrides a tools-dir copy, failed upgrades roll back on their own | [D6](decisions/D6-tool-bundles.md) |
