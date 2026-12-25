# GompeiField dashboard

The field dashboard: a Flutter desktop app for Linux and Windows ([decision D4](../docs/decisions/D4-dashboard-stack.md)). It talks to a hub (`gompeifieldd`) through the control API ([`api/openapi.yaml`](../api/openapi.yaml)), its event stream and NT4. The hub serves no web UI.

```bash
flutter run -d linux            # or -d windows
flutter build linux --release   # build/linux/x64/release/bundle/
```

## What it does

- **Connect:** hubs found over mDNS (`_gompeifield._tcp`), recent hubs, or an address (`10.1.90.2`, `hub.local:5800`, `http://…` for a `--no-tls` hub). The first time, it shows the hub's certificate fingerprint to check against `gompeifieldd tls-fingerprint`, then pins it. A hub whose certificate changes is refused until the operator accepts the new one. Saved hubs live in `~/.config/gompeifield/dashboard.json` (Linux) or `%APPDATA%\GompeiField\dashboard.json` (Windows).
- **Tools:** every tool with its state, live. A tool's page has its status, start/stop/restart/enable/disable, its actions (with a confirm step or a form for parameters when the manifest asks), its logs (live, filterable), a config form built from its JSON Schema, and its panels.
- **Panels:** declared in the tool's manifest as widgets (`value`, `boolean`, `graph`, `field`, `action`; see [TOOL-SDK](../docs/TOOL-SDK.md)), drawn from the tool's NT4 topics. Tools ship no UI code.
- **Field:** the shared field config, as a form.
- **Hub:** version, ports, the certificate fingerprint, and recording.
- Viewing never needs a password. Any change asks for the field password once per session.

## Layout

| Path | What |
|---|---|
| `lib/src/api/` | Types from the OpenAPI spec, the API client (session cookie, problem+json), certificate pinning, the event stream, mDNS discovery |
| `lib/src/nt/` | A subscribe-only NT4 client, msgpack, WPILib pose structs |
| `lib/src/forms/` | JSON Schema to form model (pure, unit tested) and the form widget |
| `lib/src/state/` | The connection's state, saved hubs |
| `lib/src/ui/` | Screens and panel widgets |

## Tests

```bash
flutter test                                     # unit and widget tests
../scripts/test-dashboard-e2e.sh ../build/linux-debug   # against a real hub (needs the C++ build)
```

The end-to-end test starts a hub with `hello-field` on a free port, sets a field password, and drives the app through connecting, panels, signing in, an action, config, logs, lifecycle, the field config and certificate changes. It runs headless under `xvfb-run` when it's installed (`GF_E2E_WINDOW=1` to watch it). `ctest` runs both when `flutter` is on `PATH` (`GOMPEIFIELD_DASHBOARD`).

Style: `dart format` (page width 120, in `analysis_options.yaml`) and `flutter analyze` with strict casts, inference and raw types.
