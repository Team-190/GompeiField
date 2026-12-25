# Conformance tests

These check the real hub and both SDKs' fake hubs against
[`api/openapi.yaml`](../../api/openapi.yaml), so the spec stays the contract
and neither the hub nor a fake can drift away from it. ctest runs them as
`conformance` (labels `conformance`, `integration`):

```bash
ctest --preset linux-debug -L conformance --output-on-failure
```

They need the Python from `scripts/setup-python.sh`, which also installs this
directory's [`requirements.txt`](requirements.txt) (jsonschema, PyYAML).
Linux only for now: the probe's entrypoint is a shell launcher, and a Windows
entrypoint must be an `.exe`. Tool bundles will bring one.

## What's here

| File | What it is |
|---|---|
| [`openapi.py`](openapi.py) | The checker. It finds the operation for a method and path, then checks the status is documented, the content type is one the spec lists, and the body matches its schema (JSON Schema 2020-12, with the spec's `$ref`s). It also checks WebSocket messages against `WsServerMessage` and `WsClientMessage`. |
| [`spec_probe.py`](spec_probe.py), [`spec-probe/`](spec-probe/) | A tool written from the spec alone, without an SDK. It sends the smallest messages the spec allows and records everything the hub sends it. Its actions answer (`probe`), never answer (`hang`), answer without `ok` (`bad-result`), or send a raw message for the test (`send`). |
| [`fake_hub_driver.cpp`](fake_hub_driver.cpp) | `gf_fake_hub_driver`: the C++ SDK's `FakeHub` driven over stdin/stdout, so the same Python test drives both fakes. |
| [`test_checker.py`](test_checker.py) | The checker fails responses that break the spec, so a pass from the other tests means something. |
| [`test_real_hub.py`](test_real_hub.py) | The real `gompeifieldd`, over HTTPS, with the probe installed. Every response goes through the checker. The last test fails if any status the spec documents for an operation was never produced. It also checks the probe's recording, the dashboard WebSocket's events, and the 401 for a bad tool token. |
| [`test_fake_hubs.py`](test_fake_hubs.py) | Both `FakeHub`s run the probe. They must accept its minimal messages with no problems, send only messages in the spec, shaped like the real hub's (same keys and JSON types), deliver actions, config, field and shutdown, and report a problem for every message in `FORBIDDEN`, each of which the checker first confirms breaks the spec. |

## When the spec changes

Change `api/openapi.yaml` first, then the hub and both fakes. A new status on
an operation fails `test_every_documented_status_was_seen` until a test
produces it. If one really can't be produced in a test, list it in
`NOT_EXERCISED` in `test_real_hub.py`, with the reason.

## Bad messages from a tool

Each message in `FORBIDDEN` (`conftest.py`) breaks `WsClientMessage`. Both
fakes must report it in `problems`, and the real hub must put a warning in the
tool's log, which the dashboard shows. The hub keeps what it can use: a log
line with a bad level is kept as `info`, and one with bad `fields` is kept
without them. It drops the rest: a heartbeat with an unknown status, a log
line with no message, an action result for a call that isn't waiting (most
often one that came after the action timeout), and an unknown message type.
An action result without a boolean `ok` gets the caller a 502, plus a warning
saying why.
