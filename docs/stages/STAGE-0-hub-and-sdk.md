# Stage 0: hub, SDK and CI

> **Status:** in progress. Decisions D1–D6 are settled (see [Architecture: Decisions](../ARCHITECTURE.md#decisions)). All six milestones are built. The Linux side is tested, including the `.deb` installed under systemd. The Windows side (MSVC build, Windows service, MSIs) is written but hasn't run. The exit criteria below are still open.

## Goal

A hub that installs as a service on Ubuntu 26.04 and Windows, runs `hello-field` (C++ and Python) through the full tool contract, and has CI testing all of it on both OSes from the first PR. This is the base every tool is built on.

## Deliverables

- `versions.json`, `scripts/setup-ubuntu.sh`, `scripts/setup-windows.ps1`
- `api/openapi.yaml`, `schemas/manifest.schema.json`, `schemas/field-config.schema.json`
- `hub/`: supervisor, registry, control API, NT4 server, config store, log store, recorder (WPILOG), mDNS, auth, platform layer (Linux and Windows)
- `dashboard/`: tool list, tool page (status, logs, form generated from the schema, actions), field config editor
- `sdk/cpp/`, `sdk/python/`: each with a fake hub
- `tools/hello-field/` in C++ and Python
- `testing/tools/`: `crash-tool`, `hang-tool`, `slow-shutdown-tool`, `bad-manifest-tool`
- `packaging/`: `.deb` and MSI for the hub (installing the service) and for the dashboard
- `.github/workflows/`: lint, build, unit, contract, integration, package-smoke (see [Testing and CI](../TESTING-AND-CI.md))
- `gompeifield` CLI: `status`, `tool list|start|stop|restart|enable|disable`, `tool install|rollback|remove|pack`, `field get|set`
- Tool bundles (`.gftool`) and the hub's Python runtime ([D6](../decisions/D6-tool-bundles.md))

## Milestones

1. **Foundation** (done, uncommitted): decision records, `versions.json`, CMake skeleton and presets, schemas, OpenAPI spec, manifest loader, supervisor state machine, dependency ordering, `gompeifieldd --validate-manifest`, CI workflow (lint, Linux and Windows build + unit tests).
2. **Hub core** (done on Linux, uncommitted; Windows code written and syntax-checked with MinGW, not yet built with MSVC or run): platform process layer, registry, config and field stores, log store, auth (field password, sessions, tool tokens), control API over cpp-httplib (D2) with the WebSocket tool channel, NT4 server and hub topics, WPILOG recorder, mDNS, `gompeifieldd run` / `set-password`, and integration tests against a misbehaving C++ test tool (`gf-test-tool`). HTTPS followed right after: OpenSSL, a self-signed certificate made on first start, fingerprint pinning, `--tls-cert`/`--tls-key`, `--no-tls`.
3. **SDKs + hello-field** (done on Linux, uncommitted): C++ and Python SDKs with fake hubs, `hello-field` in both languages, misbehaving test tools, integration and contract tests.
4. **Dashboard** (done on Linux, uncommitted; the Windows build is in CI but not yet run): a Flutter desktop app (D4, revised): connect over mDNS or by address with certificate pinning, tool list, tool pages (status, lifecycle, actions, logs, a config form built from the JSON Schema, declarative panels drawn from NT4), the field config, the hub page and recording. Hub additions: `GET /api/v1/session`, the two schema endpoints, and manifest checks for panels. Unit, widget and end-to-end tests against a real hub.
5. **Packaging** (done on Linux, uncommitted; the Windows side is written but not yet built or run): hub and dashboard packages (`.deb` through CPack, MSI through CPack and WiX v4), `gompeifieldd` as a systemd (`Type=notify`) or Windows service, a hub config file (`--config`) with several tools dirs, the `gompeifield` CLI, and install smoke tests: under systemd in a container, and on a fresh Windows runner. See [`packaging/README.md`](../../packaging/README.md).
6. **Tool bundles** (done on Linux, uncommitted; the Windows side is written but not yet run): `.gftool` install, upgrade, automatic and manual rollback, and removal in the hub (`POST /api/v1/tools`, `.../rollback`, `DELETE`), with an installed bundle overriding a tools-dir copy ([D6](../decisions/D6-tool-bundles.md)); `run.runtime = "python"` on a Python the hub package ships (Ubuntu's `python3`, or the embeddable build on Windows) with the SDK, pyntcore and websockets; the CLI's `tool install|rollback|remove|pack`; the dashboard's Install tool, Roll back and Remove buttons; the Python `hello-field` as a bundle in both packages.

## Tasks

1. ✅ Settle D1–D5. Write down each decision in `docs/decisions/` (one short file per decision).
2. ✅ Set up `versions.json` and the OS setup scripts. The external devShell flake (NixHub) exists, but it takes tools from nixpkgs rather than reading `versions.json`. It meets the minimums there.
3. ✅ (written, not yet run on GitHub) CI skeleton first: an empty hub binary and an empty test on both OSes, so every later PR is tested.
4. ✅ Schemas and the OpenAPI spec, written before the code that uses them.
5. ✅ Supervisor state machine, written as pure logic and unit tested with a fake clock, then the process control for each OS behind the platform interface (Windows side not yet run).
6. ✅ Registry, config store (JSON Schema validation) and control API, with conformance tests that check every response against `api/openapi.yaml` (`tests/conformance`).
7. ✅ NT4 server through `ntcore`, the `/GompeiField/hub/…` topics, and the recorder.
8. ✅ SDKs (C++ `sdk/cpp`, Python `sdk/python`) and their fake hubs, each with its own test suite. The conformance tests run both fakes against the spec and the real hub's messages, so a fake can't drift from the real hub.
9. ✅ `hello-field` in both languages, and contract tests that run each build under the real hub (`tests/contract`). Integration tests with the misbehaving test tools: the hub side, with `gf-test-tool`.
10. ✅ Dashboard app plus unit, widget and end-to-end tests (Linux; Windows build in CI).
11. ✅ (Linux; Windows written, not yet run) Packaging, plus install, start and uninstall smoke tests on clean machines.

## Tests that must exist

Every hub, SDK, dashboard and packaging row in [Testing and CI](../TESTING-AND-CI.md), plus the full [hub and SDK integration list](../TESTING-AND-CI.md#hub-and-sdk).

## Exit criteria

- [ ] A fresh install from the `.deb` and from the MSI starts the hub service, and `hello-field` (both languages) shows as `running` on the dashboard.
- [ ] AdvantageScope connected to the hub's NT4 server shows `hello-field`'s `Pose2d` on the 2D field.
- [ ] Every integration test in the hub and SDK list passes on Ubuntu 26.04 and Windows in CI.
- [ ] Killing the hub leaves no tool processes behind, on either OS.
- [ ] A new tool can be written from TOOL-SDK.md and `hello-field` alone, tested by someone who didn't write the SDK.
