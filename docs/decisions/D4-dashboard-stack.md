# D4: Dashboard is a Flutter desktop app; tool panels are declarative

**Status:** accepted, 2026-12-24 (revised the same day: it was a TypeScript + Lit web app served by the hub)

## Decision

- The dashboard is a **Flutter desktop app written in Dart**, built for Windows and Linux. It's installed on each laptop that runs the field. It connects to a hub by address (or finds it over mDNS) and uses only the control API and NT4. The hub serves no web UI.
- A tool's **custom panels are declarative**. The manifest lists the widgets in a panel (value readouts, booleans, graphs, a field view for poses, action buttons), each bound to one of the tool's NT topics or actions, and the dashboard draws them. Tools ship no UI code.

## Why

- The team prefers Flutter and Dart.
- A native app on the field laptops fits how the field is run. It works the same on Windows and Linux, and there's no browser in the loop.
- Declarative panels can't run arbitrary code, so a tool can't break the dashboard or reach the session, and the manifest checks catch a bad panel at install. Panels also look like the rest of the app.

## Not chosen

- **TypeScript + Lit web app, served by the hub** (the first version of this decision): web components let a tool's panel be written in any framework, but the team prefers Flutter, and tool code would have run with the operator's session.
- **Flutter web, served by the hub:** no install needed, but Flutter can't load a tool's UI code at runtime either, so it gains little over the desktop app, and it brings back the browser as a dependency.
- **Panels as HTML in an iframe:** works only on the web and looks different from the rest of the app.

## Consequences

- **Trusting the hub's certificate:** the app pins the hub's self-signed certificate by its SHA-256 fingerprint. It takes the fingerprint from mDNS (`fp`) or from `gompeifieldd tls-fingerprint`, shows it the first time, and refuses a hub whose certificate changes until the operator accepts the new one.
- **The session cookie** is kept by the app (the HttpOnly and SameSite flags don't apply outside a browser). Reads stay open and writes need the field password, as D5 says.
- **Live values** come from NT4: the app subscribes to the topics its panels use.
- **Widget kinds** grow with the stages. Stage 0 has `value`, `boolean`, `graph`, `field` and `action`; video streams come with Ground Truth (Stage 2).
- **Tests** use `flutter test` for logic and widgets, and `integration_test` on Linux (under Xvfb in CI) against a real hub running the test tools. See [Testing and CI](../TESTING-AND-CI.md).
- **Packaging** adds a Flutter desktop build per platform (Stage 0, packaging milestone).
