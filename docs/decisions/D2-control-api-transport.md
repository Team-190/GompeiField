# D2: Control API is HTTP/JSON + WebSocket, described by OpenAPI

**Status:** accepted, 2026-12-24

## Decision

Tools and the dashboard talk to the hub over HTTP/JSON plus one WebSocket per client (events, registration, heartbeats, actions, shutdown). The contract is [`api/openapi.yaml`](../../api/openapi.yaml). Errors are RFC 9457 problem+json.

## Why

- Works from any language with no gateway in between: the SDKs, the dashboard app ([D4](D4-dashboard-stack.md)) and scripts all use it directly.
- The OpenAPI spec lets CI check the server against the contract, and lets the SDKs be written against it.
- Easy to debug with `curl`.

## Not chosen

- **gRPC:** stricter typing and code generation, but needs generated stubs in every client, and it's harder for a third-party tool author to use from a script.

## Consequences

- **Library: [cpp-httplib](https://github.com/yhirose/cpp-httplib)** (v0.72.0, pinned in `versions.json`), chosen while building the hub core. It is header-only, MIT, builds the same with GCC and MSVC, and has both the server and a WebSocket client (the test tool and the C++ SDK use the client). It is also what GompeiVision already uses. It runs one thread per connection, which is fine for a field: a few tools and a few dashboards, not thousands of clients. Considered: Boost.Beast (more capable, much heavier to build and use), uWebSockets (fast, but its build is harder on Windows), and WPILib's wpinet (has an HTTP server, but its WebSocket API is tied to libuv loops and isn't a stable public interface).
- **HTTPS with a self-signed certificate per install** (added right after hub core). OpenSSL 3 (system library: `libssl-dev` on Ubuntu, the Shining Light build on Windows, `pkgs.openssl` in the dev shell) through cpp-httplib. On first start the hub makes an EC P-256 key and a self-signed certificate valid for 10 years in `<data-dir>/tls/` (key mode 0600 on Linux), with `localhost`, the host name, `<host>.local`, `127.0.0.1`, `::1` and a specific bind address as SANs. It never replaces those files, so a pinned fingerprint stays valid; an operator can pass their own with `--tls-cert`/`--tls-key`. Clients pin the SHA-256 fingerprint (`GET /api/v1/hub`, `gompeifieldd tls-fingerprint`, the hub log, mDNS TXT `fp`); tools get the certificate file in `GOMPEIFIELD_HUB_CA` and verify against it. The session cookie is `Secure`. `--no-tls` (and the `GOMPEIFIELD_TLS=OFF` build) serve plain HTTP, for debugging only. MbedTLS was considered so it could be built from source like the other dependencies, but cpp-httplib needs its threading layer, which on Windows means writing a custom implementation. NT4 itself stays unencrypted (WPILib has no TLS for NT4).
- Data still goes over NT4, and media over side channels. The control API is only for control.
