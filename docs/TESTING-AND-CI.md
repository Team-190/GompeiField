# Testing and CI

> **Status:** design draft. The CI skeleton is built before any tool, and each tool adds its own tests.

## Principles

1. **Test on the platforms we ship to.** CI runs on Ubuntu 26.04 and Windows with native toolchains, not under Nix. That's where GompeiField actually runs.
2. **Every component has unit tests, and every interface has a contract test.** Every way the parts connect (hub ↔ tool, tool ↔ router, tool ↔ AdvantageScope) has an integration test.
3. **No hardware needed to merge.** Hardware gets simulated (synthetic camera scenes, OpenWrt in a VM, network namespaces). Real-hardware runs add confidence, but they never block a merge.
4. **Regressions in numbers count as failures.** Ground Truth accuracy and latency, and hub restart times, are checked against thresholds, not just "it ran".

## CI pipeline (GitHub Actions)

Runs on every PR and on pushes to `main`:

```
lint ──▶ build (matrix) ──▶ unit (matrix) ──▶ contract ──▶ integration (matrix) ──▶ package + smoke (matrix)
                                                                  │
                                                     nightly: dataset regression, HIL (self-hosted)
```

| Job | Ubuntu 26.04 | Windows | Notes |
|---|---|---|---|
| `lint` | ✓ | | `clang-format`, `gersemi` (CMake format), `clang-tidy`, `ruff`, `mypy`, `dart format` and `flutter analyze` (dashboard), markdown link check, manifest/schema validation |
| `build` | ✓ | ✓ | CMake presets for Debug, plus Release with sanitizers (ASan/UBSan on Linux). Python wheels, and the dashboard app for Linux and Windows (`flutter build`) |
| `unit` | ✓ | ✓ | GoogleTest, pytest, `flutter test` |
| `coverage` | ✓ | ✓ | `scripts/coverage.sh`: every test again, counting lines and branches. Fails if any we ship wasn't run ([Coverage](#coverage)). On Windows, `scripts/coverage.ps1` only reports, for now. Both upload HTML reports |
| `contract` | ✓ | | OpenAPI conformance, manifest ↔ NT topic checks, stream spec checks |
| `integration` | ✓ | ✓ | Real hub plus tools in processes. The Linux-only parts are marked below |
| `package-smoke` | ✓ | ✓ | Build the `.deb`s and the MSIs (`package-linux`, `package-windows`), then install them on a clean machine: an Ubuntu 26.04 container with systemd as PID 1, a fresh Windows runner. Checks the service, `hellofield`, the CLI, a killed hub taking its tools with it and coming back, the dashboard starting, and a clean uninstall (`packaging/tests/`) |
| `nightly-datasets` | ✓ | | Full Ground Truth dataset replay, and the longer soak tests |
| `hil` (manual or nightly) | self-hosted | self-hosted | Real cameras, V2 radio and OpenWrt router. Never a required check |

Dependency versions come from `versions.json`. A setup step for each OS (`scripts/setup-ubuntu.sh`, `scripts/setup-windows.ps1`) installs exactly those versions and caches them. If CI fails but the devShell works, `versions.json` is the first thing to check.

### Merge rules

- Required checks: `lint`, `build`, `unit`, `coverage`, `contract`, `integration` and `package-smoke`, on both OSes where they run there (but not `coverage` on Windows yet).
- Every line and branch we ship is run by a test, or says why it can't be ([Coverage](#coverage)).
- Test fixtures and datasets larger than 1 MB live in Git LFS.
- A flaky test gets quarantined (marked and tracked in an issue) within a week, or fixed. Flaky tests are never retried silently.

## Coverage

100% of the lines and branches in `common/`, `hub/`, `sdk/`, `tools/` and `dashboard/lib/` must be run by some test, in C++, Python and Dart. Unit, integration, contract and conformance tests all count. A file no test loads counts as missed.

```
scripts/setup-python.sh --coverage   # once; on Ubuntu, also scripts/setup-ubuntu.sh --dashboard --coverage
scripts/coverage.sh                  # runs every test, lists what was missed, fails if anything was
```

A branch is one way a decision can go. `if (a && b)` is one line but four branches: `a` true and false, `b` true and false. The script prints a missed one as `file:line:column: never true`.

- **It's a floor, not the goal.** Code that ran isn't code that was checked: tests still have to assert what it does.
- **C++** is measured with Clang, which lists only the decisions in the source. (GCC adds branches of its own that no test can reach.)
- **Dart** is coarser. It reports whether each block, early `return` and `switch` arm ever ran, so it can't see that an `if` was never false, or into `&&`, `||` and `?:`.
- **Leaving code out** needs a marker with the reason on the same line, and lint rejects one without. Only for what a test can't make happen, such as `fork` failing, or can't make happen reliably, such as a race:
  - C++: `// LCOV_EXCL_LINE: <why>`, or `LCOV_EXCL_START: <why>` to `LCOV_EXCL_STOP`. To leave out only a line's branches: `// LCOV_EXCL_BR_LINE: <why>`. A marker on a line of its own is about the next line.
  - Python: `# pragma: no cover - <why>`, or `# pragma: no branch - <why>`
  - Dart: `// coverage:ignore-line <why>`, or `coverage:ignore-start <why>` to `coverage:ignore-end` (letters, digits and spaces only)
  - The decision directly above left-out code is left out with it.
- **Exceptions for now** are the `LIMITS` in `scripts/check_coverage.py`, each with its reason. Only the Windows job has one.
- **Windows-only code** (`process_windows.cpp` and `_WIN32` blocks) is measured by `scripts/coverage.ps1` in its own job. It only reports so far: once the number is known, raise the `windows` limits to it, then to 100. Counts from processes that get killed are lost there, so some code may need a marker.
- **Not measured:** the Flutter runners, which are generated.

## Unit tests

| Component | What's tested | Framework |
|---|---|---|
| Hub: supervisor | State machine transitions, backoff timing (fake clock), crash-loop disable, dependency ordering, cycle detection | GoogleTest |
| Hub: registry and config | Manifest parsing and validation, JSON Schema validation, config versioning, field config | GoogleTest |
| Hub: control API | Each handler, given request → response, auth checks, problem+json errors | GoogleTest |
| Hub: platform layer | Each OS implementation, behind the interface, tested on its own OS (spawn/kill/group, service hooks with fakes) | GoogleTest |
| SDKs | Env parsing, registration and heartbeat logic against the fake hub, action dispatch, error mapping | GoogleTest, pytest |
| Ground Truth: calibration | Intrinsics on synthetic checkerboard/ChArUco images; the field solve on simulated views from ceiling and bridge cameras (convergence; camera poses, marks and an as-built tag map recovered from a perturbed layout; robots as links between cameras; robust loss against bad detections); telling a bumped camera from a moved mark or a moved field; re-localization limits and the fit-quality gate; tag layout export that WPILib's parser accepts | GoogleTest |
| Ground Truth: geometry | Triangulation, multi-view fusion, reprojection error on known poses | GoogleTest |
| Ground Truth: tracking | EKF predict/update, data association (gating, ID swaps), track birth/death, tag-ID-to-team assignment | GoogleTest |
| Ground Truth: ML fallback | Pre/post-processing of model output, bumper colour classification, OCR result parsing on fixture crops | pytest |
| Field Radio | Turning the declarative field config into OpenWrt UCI (network, wireless, dhcp, firewall), compared against golden files. Subnet allocation for each team. Config diffing. The router client and controller against a mock router (HTTPS, sessions, staged changes, rollback) | GoogleTest |
| Dashboard | Building a form from a JSON Schema and checking values against it, the API client (cookies, problem+json, 422 paths), certificate pinning against a real self-signed server, the event stream's reconnects, the NT4 client and msgpack, pose decoding, saved hubs, and widget tests for the form, a live panel and the connect/trust flow | `flutter test` |
| AdvantageScope Live Video tab | Stream advertisement parsing, source selection, timestamp alignment | AdvantageScope's own test setup (upstream conventions) |

## Contract tests

These catch the places where two parts disagree:

- **OpenAPI conformance.** Every response from a running hub is checked against `api/openapi.yaml`, and every status the spec documents must be produced by some test.
- **SDK against fake hub, and fake hub against real hub.** The SDKs' fake hub runs the same contract suite as the real hub, so the fake can't drift away from what the real hub does.
- **Manifest against runtime.** For every tool in the repo: start it under the hub, collect the NT topics it actually publishes and the streams it advertises, and fail if they differ from the manifest.
- **Stream spec.** Every advertised stream parses with the reference parser used by the AdvantageScope tab.

What runs now (`ctest -L contract`): `fieldradio` under the real hub, setting up a mock router, with its NT topics checked against its manifest. For `hellofield`, `tests/contract/` installs each build of `hellofield` (C++ and Python) under the real `gompeifieldd`, over HTTPS, and checks the same things for both. It reaches `running`; the NT topics under `/GompeiField/hellofield/` are exactly the manifest's, with their struct schemas; it publishes at the configured rate and follows a config change without restarting; the hub rejects a config that fails the schema; `reset-counter` works through the API; and `stop` ends it with exit code 0 on the shutdown message. Each SDK also has its own suite against its fake hub (`ctest -L sdk`), which fails on anything the fake hub lists in `problems`.

OpenAPI conformance (`ctest -L conformance`, Linux): [`tests/conformance/`](../tests/conformance/README.md) runs a probe tool, written from the spec without an SDK, under the real hub and under both fake hubs. Against the real hub, every HTTP response and WebSocket message is checked against `api/openapi.yaml`, and the run fails if a status the spec documents was never produced. Each fake must send only messages in the spec, shaped like the real hub's, and must report every message the spec forbids. Not yet: streams.

## Integration tests

Integration tests run the real hub binary and real tool processes, on both OSes unless marked.

### Hub and SDK

With the hub plus `hellofield` (C++ and Python) plus test tools that misbehave on purpose:

The hub half of this list runs now: `hub/tests/integration/` starts the real `gompeifieldd` against copies of `gf-test-tool`, a C++ tool with `--mode normal|crash|hang|ignore-shutdown|no-register|bad-sha`, and drives it over HTTP, WebSocket and NT4 (`ctest --preset linux-debug -L integration`). They run over HTTPS with the hub's own certificate, and also check fingerprint reporting, operator-supplied certificates, a mismatched key, untrusting clients and `--no-tls`. `cli.gompeifield` runs the hub from a config file, checks systemd's notify messages, and drives every `gompeifield` CLI command against it. `hellofield` and the SDKs are covered by the contract tests above. A hub killed under its service manager, and coming back, is covered by the package smoke tests. Tool bundles: `hub/tests/bundle_test.cpp` unpacks and refuses hand-made zips (unsafe names, symlinks, case clashes, sizes) and tests the version store; `hub/tests/integration/bundle_integration_test.cpp` installs, upgrades, rolls back (on its own after a crash, a missed registration or a config the upgrade set aside, and by request), removes, and restarts the hub over bundles built with `bundle::pack`; the contract tests install the Python `hellofield` bundle over the C++ one and remove it; `cli.gompeifield` packs, installs, rolls back and removes with the CLI; the package smoke tests install the packaged Python bundle on a clean machine.

- registration, config delivery and live config change
- an action called from the API reaches the tool, and the result comes back
- an NT4 client (`ntcore`) sees the declared topics with the right types
- `crash-tool` causes backoff restarts, then `disabled` after a crash loop
- `hang-tool` causes `degraded`, then a restart
- `slow-shutdown-tool` gets force-killed after `shutdown_timeout`, and its child processes die too (tested on Windows Job Objects and Linux process groups)
- the hub itself gets killed: no orphaned tool processes, and a clean restart
- a bad tool bundle gets refused, and a failed upgrade rolls back

### Ground Truth

- **Synthetic scenes:** a scene generator renders the rig's camera views (straight-down ceiling cameras and tilted bridge cameras) of a field with wall tags, upward marks and robots carrying top tags, from known 3D poses and known camera calibrations. It adds noise, blur, occlusion and lighting changes. The full pipeline runs on those frames and the test checks:
  - position error (RMS and 95th percentile) and heading error are under the thresholds in [ground-truth.md](tools/ground-truth.md#goals)
  - correct team IDs, and ID swaps per minute under a threshold
  - end-to-end latency under the budget, on the CI runner (with a separate, looser threshold, since CI runners are slower)
  - calibration changes during a run: a camera bumped within the limits is re-localized on its own, and robot accuracy recovers in time; a large bump marks the camera `degraded` and its measurements never reach the tracker; a moved mark is followed by the as-built map; a moved field is followed as one event; a bumped camera with no marks in view is corrected once a robot drives through its overlap
- **Recorded datasets:** real multi-camera recordings with surveyed ground truth. The full set replays nightly, and a short slice runs on every PR.
- **Outputs:** an NT4 client checks pose topics and timestamps. A stream client checks that the stitched and raw streams start, report the advertised codec and keep frame rate.

### Field Radio (Linux runner)

What runs now: `tests/fieldradio/openwrt_vm_test.py --build build/linux-debug`, by hand, in about a minute. It needs QEMU, `ip` and unprivileged user namespaces, but not root, and doesn't touch the machine's own network. It covers the list below except mDNS and the WiFi client uplink. It also checks that the router undoes a change that cuts the hub off, and that nothing upstream can connect to the router itself. The virtual router has no WiFi, so the wireless settings are only checked against golden files. It isn't a CI job yet.

```
  netns "client" ──veth── ┐
  netns "robot"  ──veth── fake-v2 bridge ──veth── ┤ OpenWrt x86 VM (QEMU) ├──veth── netns "uplink" (fake internet + DNS)
  netns "hub"    ──veth── ┘
```

- Boot the official x86-64 OpenWrt image (version pinned in `versions.json`) in QEMU, wired to Linux network namespaces.
- The Field Radio tool, running in the `hub` namespace, applies its config through the real ubus/UCI interfaces.
- Checks:
  - `client` gets DHCP and reaches `uplink` (fake internet) and `robot` (`10.TE.AM.2`) at the same time
  - `uplink` can't start connections to `robot` or `client`
  - robot traffic doesn't leave through the uplink
  - DNS works for clients
  - the hub's fixed address and mDNS reach clients
  - `backup-router`, then `restore-router`, gives back the same UCI state
  - re-applying the same config changes nothing (idempotence)
- Uplink modes: WAN Ethernet, and WiFi client mode (simulated as a second uplink interface).
- On Windows, the tool's unit tests and an API-level test against a mock ubus server run. The tool runs fine on Windows since it only talks to the router over the network, but the network simulation is Linux-only.

### Dashboard and AdvantageScope tab

- The dashboard app against a real hub running `hellofield` (`dashboard/integration_test`, run by `scripts/test-dashboard-e2e.sh`, headless under Xvfb; ctest `dashboard-e2e`): trusting the hub's certificate, the tool list, a panel's live NT4 values, signing in (wrong password first), an action, a config form with local checks and a save, logs, stop and start, the field config, reconnecting to a pinned hub, and refusing a changed certificate until the operator accepts it. Linux only; on Windows CI builds the app and runs its unit tests. Stream preview comes with Ground Truth.
- Electron/Playwright tests for the Live Video tab against a mock stream server (MJPEG and H.264 sources), in our AdvantageScope fork's CI until the tab is upstreamed.

## Soak and performance

- Nightly runs: an 8-hour soak of the hub plus all tools on synthetic inputs, checking memory growth, file handle leaks and restart counts.
- Benchmarks tracked over time: hub tool start latency, NT4 publish rate, Ground Truth latency per stage. Results are stored as CI artifacts and compared against `main`.

## Hardware-in-the-loop (later)

A self-hosted runner (one Ubuntu machine, plus a Windows machine later), with:

- 2+ real cameras looking at a small tag board and a robot on a turntable or small drivetrain
- a VH-109 V2 in AP mode and the reference OpenWrt router, with a real V2-equipped robot radio

It runs on demand (by a PR label) and nightly. Results get posted to the PR, but HIL is never a required check.

## Coverage map

Every component in [Architecture](ARCHITECTURE.md) and the tool docs is listed in at least one table above. When a new component is added, a row here must come with it in the same PR.
