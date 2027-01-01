# GompeiField Tool SDK

> **Status:** implemented by the hub and both SDKs; `streams` is specified but not used yet. This doc is the contract between the hub and every tool, first-party or third-party. If a tool follows it, the hub can run it.

A tool is:

1. a **manifest** (`gompeifield-tool.toml`) saying what it is and what it needs,
2. a **process** the hub starts, which registers over the control API and then publishes over NT4,
3. optionally, **media streams** it serves itself and **dashboard panels** the dashboard draws from the manifest.

The SDKs (C++ and Python first) are thin wrappers over the [control API](ARCHITECTURE.md#control-api) and `ntcore`. A tool in any other language can implement the contract directly from the OpenAPI spec.

## Manifest

```toml
# gompeifield-tool.toml
[tool]
id          = "hellofield"             # [a-z0-9-], unique per hub; becomes /GompeiField/<id>/
name        = "Hello Field"
version     = "0.1.0"                  # semver
sdk_version = "1"                      # contract major version this tool targets
description = "Publishes a heartbeat counter and a fake robot pose."
license     = "BSD-3-Clause"
authors     = ["Team 190"]

[run]
runtime     = "native"                 # native (default) | python: see Bundles
platforms   = ["linux-x86_64", "windows-x86_64"]
entrypoint.linux-x86_64   = "bin/hellofield"
entrypoint.windows-x86_64 = "bin/hellofield.exe"
args             = []
startup_timeout  = "15s"
shutdown_timeout = "5s"
restart          = "on-failure"        # on-failure | always | never

[requires]
depends_on  = []                       # other tool ids that must be running first
hardware    = []                       # e.g. ["camera:any"], ["network:openwrt-router"]
permissions = []                       # e.g. ["network.lan"], ["usb"], ["elevated"] (see below)

[config]
schema  = "config.schema.json"         # JSON Schema 2020-12
default = "config.default.json"

[[nt.publishes]]
topic = "counter"                      # relative to /GompeiField/hellofield/
type  = "int"
[[nt.publishes]]
topic = "pose"
type  = "struct:Pose2d"

[[nt.subscribes]]
topic = "/GompeiField/hub/field/version"
type  = "int"

[[streams]]                            # media this tool serves (see Live Video spec)
name  = "preview"
kind  = "video"

[[actions]]
id          = "reset-counter"
label       = "Reset counter"
confirm     = false
params      = {}                       # JSON Schema fragment for action parameters

[[ui.panels]]                          # optional dashboard panels, drawn by the dashboard (D4)
id    = "main"
label = "Hello"

[[ui.panels.widgets]]
kind  = "value"                        # value | boolean | graph | field | action
topic = "counter"                      # one of this tool's nt.publishes
label = "Counter"

[[ui.panels.widgets]]
kind     = "graph"
topic    = "counter"
window_s = 20                          # graph only: seconds of history
width    = 2                           # grid columns, 1-4

[[ui.panels.widgets]]
kind  = "field"                        # poses on a top-down field
topic = "pose"

[[ui.panels.widgets]]
kind   = "action"                      # a button for one of [[actions]]
action = "reset-counter"
```

### Field rules

| Field | Rule |
|---|---|
| `tool.id` | Unique, stable, lowercase. Changing it means a new tool |
| `tool.sdk_version` | The hub refuses a tool whose contract major version it doesn't support |
| `run.platforms` | Must list every platform it has an entrypoint for, and nothing else. A bundle must carry the entrypoint for every platform it lists |
| `run.runtime` | `native`: the entrypoint is an executable. `python`: it's a script the hub runs on its own Python (see [Bundles](#bundles)); give the same script for every platform |
| `requires.permissions` | `elevated` needs a person to approve it in the dashboard when the tool is first enabled. First-party tools try not to need it |
| `nt.publishes` | Every topic the tool publishes must be listed. Contract tests check this |
| `config.schema` | Required, even if it's `{}`. The hub validates every config change against it |
| `ui.panels` | Widgets show only the tool's own `nt.publishes` topics, with a type the widget can draw: `value` (int, double, float, boolean, string), `boolean` (boolean), `graph` (int, double, float), `field` (`struct:Pose2d`, `struct:Pose3d` and their arrays). `action` widgets name one of the tool's `[[actions]]`. Tools ship no UI code |
| `streams` | Each stream must also be advertised at runtime, following the [stream advertisement spec](advantagescope-live-video.md#stream-advertisement-spec) |

The manifest schema itself lives in `schemas/manifest.schema.json`. CI checks every manifest in the repo against it.

## Environment

The hub starts every tool with these variables:

| Variable | Meaning |
|---|---|
| `GOMPEIFIELD_HUB_URL` | Control API base URL, e.g. `https://127.0.0.1:5800` (`http://` only on a hub started with `--no-tls`) |
| `GOMPEIFIELD_HUB_CA` | Path to the hub's certificate (PEM). Trust exactly this file when connecting to the hub, with certificate checking on. Unset without TLS. |
| `GOMPEIFIELD_TOOL_ID` | The tool's id |
| `GOMPEIFIELD_TOKEN` | Token for this launch; tools send it on every API call |
| `GOMPEIFIELD_NT_SERVER` | NT4 server address, e.g. `127.0.0.1:5810` |
| `GOMPEIFIELD_DATA_DIR` | Writable data directory for the tool, kept across restarts |
| `GOMPEIFIELD_LOG_LEVEL` | `debug`, `info`, `warn` or `error` |

## Lifecycle

```
 hub spawns process
        │
        ▼
  register ──(manifest hash, pid, endpoints)──▶ hub checks manifest matches the installed one
        │
        ▼
  configure ◀── hub sends validated config + field config
        │            (sent again on every config.changed / field.changed)
        ▼
    running ── heartbeat every 1 s ──▶ hub
        │      ◀── action calls  ── hub
        │      ── status / log events ──▶ hub
        ▼
  shutdown ◀── hub sends shutdown (graceful, within shutdown_timeout)
        │
        ▼
    exit 0
```

Rules:

- **Register first.** Publish nothing on NT4 before registration succeeds.
- **Configure is idempotent.** A tool must handle a new config at any time, applying it live or restarting its internals. It never gets a config that fails the schema.
- **Heartbeats carry status:** `ok`, `degraded` (with a reason), or `error` (with a reason). The dashboard shows the reason.
- **Graceful shutdown is a message, not a signal,** so it works the same on Windows and Linux. A tool should flush, unpublish and exit within `shutdown_timeout`. After that the hub ends the process group.
- **Exit codes:** `0` is a normal stop. `78` (`EX_CONFIG`) means "can't run with this config" and the hub won't retry until the config changes. Anything else is treated as a crash.

## Errors and logging

- API errors come back as RFC 9457 problem+json. The SDKs turn them into one error type per language.
- Write structured logs through the SDK (`log.info("msg", key=value)`). Plain stdout/stderr is also captured, at `info` and `warn` level.
- Tool-defined actions return `{ "ok": bool, "message": str, "data": object }`.

## SDKs

| SDK | Language | Built on | Where |
|---|---|---|---|
| `gompeifield-sdk-cpp` | C++20 | `ntcore`, cpp-httplib (WebSocket, OpenSSL) | `sdk/cpp/` (CMake target `gompeifield::sdk`) |
| `gompeifield-sdk-python` | Python 3.12+ | `pyntcore` (RobotPy), `websockets` | `sdk/python/` (package `gompeifield`) |

Both SDKs expose the same small surface, and the [contract tests](TESTING-AND-CI.md#contract-tests) run the same checks against a tool built with each.

```python
import sys
from gompeifield import ActionResult, ConfigError, Health, Tool
from gompeifield.geometry import Pose2d

tool = Tool.from_env()                              # reads the GOMPEIFIELD_* environment
pose = tool.nt.publish_struct("pose", Pose2d)       # must match [[nt.publishes]]

@tool.on_configure                                  # at start and on every change
def configure(config, field):
    if config["publish_rate_hz"] > 50:
        raise ConfigError("too fast for this camera")  # exits 78

@tool.action("reset-counter")                       # must match [[actions]]
def reset(params):
    return ActionResult.success("reset", {"previous": 3})

@tool.every(0.1)                                    # from the first configure until shutdown
def tick():
    pose.set(Pose2d.of(1.0, 2.0, 0.5))
    tool.log.info("tick", n=1)                      # structured log
    tool.set_health(Health.OK)

sys.exit(tool.run())                                # registers, heartbeats, handles shutdown
```

```cpp
auto tool = gompeifield::sdk::Tool::fromEnv();
auto pose = tool.nt().publishStruct<sdk::Pose2d>("pose");
tool.onConfigure([&](const sdk::json& config, const sdk::json& field) { /* throw sdk::ConfigError */ });
tool.action("reset-counter", [&](const sdk::json&) { return sdk::ActionResult::success("reset"); });
auto tick = tool.every(100ms, [&] { pose.Set(sdk::Pose2d::of(1, 2, 0.5)); });
return tool.run();
```

What the SDKs do for a tool:

- **Register first.** The NT4 client only starts once the hub accepts the registration, so nothing is published before then (values set earlier go out on connect). Logs written before then are held and sent right after.
- **Check against the manifest.** Publishing or subscribing to a topic, or handling an action, that the manifest doesn't declare (or declares with another type) is an `SdkError` at startup, not a surprise in the field. The SDK hashes the manifest for `register`, so a tool can't run against a manifest the hub didn't install.
- **One callback thread.** Configure, actions, periodic work and shutdown run one at a time on a single SDK thread, so a tool's own state needs no locks if only callbacks touch it. Hand slow work to your own thread.
- **Exit codes.** `run()` returns `0` after a shutdown, `78` after a `ConfigError`, and `1` if the hub can't be reached, rejects the tool or goes away, or periodic work throws. An exception in an action becomes a failed `ActionResult` with its message.
- **TLS.** The SDKs connect over `wss://` and trust exactly `GOMPEIFIELD_HUB_CA`, with certificate checking on.
- **Field geometry.** `Pose2d`, `Pose3d` and their parts publish as WPILib structs (`struct:Pose2d`, ...) with WPILib's names, schemas and byte layout, so AdvantageScope draws them. wpimath types work too.

Each SDK also includes a **fake hub** for tests: `gompeifield::sdk::testing::FakeHub` (target `gompeifield::sdk_testing`) and `gompeifield.testing.FakeHub`. It's a small in-process server that implements the tool channel and an NT4 server. It sends `registered` and `configure` like the hub, lets a test call actions, change config and send `shutdown`, records heartbeats and logs, and lists anything the real hub would refuse in `problems`. Tool authors can test their tool without a real hub; the SDKs' own tests run against it.

## Example tool: `hellofield`

`tools/hellofield/` is written twice against one manifest: `cpp/main.cpp` (C++ SDK) and `python/hellofield.py` (Python SDK). It publishes a counter and a fake robot `Pose2d` driving a circle around the middle of the field, has one action (`reset-counter`), and follows its config (`publish_rate_hz`, `fake_pose_radius_m`) live. It's the contract tests' target and the template for new tools. The build puts each version in a ready-to-install tool directory, `<build>/tools/cpp/hellofield/` and `<build>/tools/python/hellofield/`. The Python one's manifest is the shared one with `runtime = "python"` and the script as the entrypoint. It's also packed as `<build>/tools/bundles/hellofield-<version>-python.gftool`, which the hub package ships as an example to install over the C++ one.

It doesn't have a media stream or a dashboard panel.

## Bundles

A **bundle** (`.gftool`) is how a tool is installed on a hub without a new hub package: a zip of the tool's directory, with `gompeifield-tool.toml` at the top. [Decision D6](decisions/D6-tool-bundles.md) explains the choices.

```sh
gompeifield tool pack my-tool/          # checks it as the hub would, writes my-tool-<version>.gftool
gompeifield tool install my-tool-1.2.0.gftool   # install or upgrade; waits until it runs (or rolls back)
gompeifield tool rollback my-tool       # back to the previous version (again: forward)
gompeifield tool remove my-tool         # the tools-dir copy, if there is one, takes over
```

- **What goes in it.** Everything under the tool's directory except dot-files: the manifest, the config schema and default, and the entrypoint for **every** platform the manifest lists. A native tool built for one platform should list only that one (one bundle per platform). Executables in `bin/` get the execute bit when unpacked.
- **What the hub refuses** (422, with a path and a reason for each problem, before anything changes): anything that isn't a zip, absolute paths, `..`, backslashes, names Windows can't hold, names that differ only in case, symlinks, encrypted entries, more than 20000 entries, a file over 1 GiB or 2 GiB in all, and a bundle larger than the hub's `max_bundle_bytes` (512 MiB by default; 413). Then the same checks as a tools-dir tool: the manifest schema and field rules, a platform this hub runs, and a default config the schema accepts.
- **Python tools.** With `run.runtime = "python"`, the bundle carries only the tool's own code. The hub runs the entrypoint with its own Python (`python -u <entrypoint> <args>`), in the tool's directory, with `lib/` (if the bundle has one) and the Python SDK, pyntcore and websockets on `PYTHONPATH`. Put any other pure-Python dependency in `lib/`. A hub without a Python runtime (`python` in its config, or `--python`) marks such a tool `crashed` with that reason.
- **Upgrades.** Installing a bundle for a tool that's already there stops the running version, puts the new one in place, and starts it if the old one was meant to run. Its config is kept if the new schema accepts it; if not, the new version starts from its defaults and the old config is kept aside, to come back on a rollback. For a probation time after the upgrade (30 s by default), a crash, exit code 78 or a missed registration rolls it back on its own. `GET /api/v1/tools/{id}` shows `source`, `previous_version`, `on_probation`, `upgrading` and `last_rollback`.
- **Same id as a tools-dir tool.** The installed bundle wins, and stays across hub restarts. Removing it, or rolling back past the first bundle, brings the tools-dir copy back.

## How the first-party tools use the contract

| Manifest field | Ground Truth | Field Radio |
|---|---|---|
| `id` | `groundtruth` | `fieldradio` |
| `platforms` | `linux-x86_64`, `windows-x86_64` (Windows with the time-sync limits in [Architecture](ARCHITECTURE.md#time)) | `linux-x86_64`, `windows-x86_64` (it talks to the router over the network, so both work) |
| `depends_on` | none | none |
| `hardware` | `camera:any` (one or more) | `network:openwrt-router` |
| `permissions` | `usb`, `network.lan` | `network.lan` |
| `config.schema` | cameras, calibration set, robot tag map, tracking params, stream settings | router address and credentials ref, SSIDs, uplink mode, team subnets |
| `nt.publishes` | `robots/<team>/pose` (`struct:Pose3d`), `robots/<team>/pose2d` (`struct:Pose2d`), `robots/<team>/velocity` (`struct:ChassisSpeeds`), `robots/<team>/covariance` and `robots/<team>/covariance2d` (`double[]`), `robots/poses` (`struct:Pose3d[]`), `robots/teams` (`int[]`), `cameras/<n>/status`, `cameras/<n>/pose`, `calibration/version`, `field/tags`, `latency_ms` | `router/up`, `router/status`, `network/status`, `network/pending_changes`, `uplink/up`, `uplink/address`, `uplink/download_mbps`, `uplink/upload_mbps`, `clients/count`, `robot/radio`, `robot/controller` |
| `streams` | `stitched` (top-down), `camera-<n>` (raw) | none |
| `actions` | `calibrate-intrinsics`, `solve-extrinsics`, `accept-camera-pose`, `export-tag-layout`, `start-recording` | `apply-network`, `backup-router`, `restore-router`, `test-uplink` |
| `ui.panels` | camera grid, calibration wizard | network status, uplink graph, actions |
