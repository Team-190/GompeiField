"""spec-probe: a tool written straight from api/openapi.yaml, without an SDK.

It speaks the tool control channel with the smallest messages the spec allows,
and records every message the hub sends it (one JSON object per line, appended
across restarts) in <GOMPEIFIELD_DATA_DIR>/probe-record.jsonl. The conformance tests run it under
the real hub and under both SDKs' fake hubs, then check each recording against
the spec and against each other.

    python spec_probe.py <path to its gompeifield-tool.toml>

Behaviour:
  - sends `register` (only the required fields), then `heartbeat` (ok) at the
    hub's interval, and one `log` with fields
  - answers `action.call`:
      probe       an ok `action.result` echoing the params
      send        first sends params.message to the hub as it is (the tests
                  use it for messages the spec forbids), then answers ok
      hang        never answers (the hub's action timeout)
      bad-result  answers with a result that has no `ok`
  - on `shutdown`, waits config.shutdown_delay_ms (default 0), then closes
    and exits 0
"""

from __future__ import annotations

import hashlib
import json
import os
import ssl
import sys
import threading
import time
from pathlib import Path

from websockets.exceptions import ConnectionClosed
from websockets.sync.client import connect


def main() -> int:
    manifest = Path(sys.argv[1])
    hub_url = os.environ["GOMPEIFIELD_HUB_URL"].rstrip("/")
    tool_id = os.environ["GOMPEIFIELD_TOOL_ID"]
    token = os.environ["GOMPEIFIELD_TOKEN"]
    data_dir = Path(os.environ["GOMPEIFIELD_DATA_DIR"])
    ca = os.environ.get("GOMPEIFIELD_HUB_CA", "")
    data_dir.mkdir(parents=True, exist_ok=True)
    record = (data_dir / "probe-record.jsonl").open("a", encoding="utf-8")

    if hub_url.startswith("https://"):
        url = "wss://" + hub_url[len("https://") :] + "/api/v1/ws"
        context: ssl.SSLContext | None = ssl.create_default_context(cafile=ca or None)
    else:
        url = "ws://" + hub_url[len("http://") :] + "/api/v1/ws"
        context = None

    send_lock = threading.Lock()
    config: dict[str, object] = {}
    stop = threading.Event()

    with connect(
        url, ssl=context, additional_headers={"Authorization": f"Bearer {token}"}, compression=None
    ) as ws:

        def send(message: dict[str, object]) -> None:
            with send_lock:
                ws.send(json.dumps(message))

        def heartbeat(interval: float) -> None:
            while not stop.wait(interval):
                try:
                    send({"type": "heartbeat", "status": "ok"})
                except ConnectionClosed:
                    return

        send(
            {
                "type": "register",
                "tool_id": tool_id,
                "manifest_sha256": hashlib.sha256(manifest.read_bytes()).hexdigest(),
                "pid": os.getpid(),
                "sdk_version": "1",
            }
        )
        try:
            for text in ws:
                message = json.loads(text)
                record.write(json.dumps(message, sort_keys=True) + "\n")
                record.flush()
                kind = message.get("type")
                if kind == "configure":
                    config = message["config"]["config"]
                if kind == "registered":
                    interval = message["heartbeat_interval_ms"] / 1000.0
                    send({"type": "heartbeat", "status": "ok"})
                    threading.Thread(target=heartbeat, args=(interval,), daemon=True).start()
                    send({"type": "log", "level": "info", "message": "probe up", "fields": {"probe": True}})
                elif kind == "action.call":
                    action = message["action"]
                    params = message.get("params") or {}
                    if action == "hang":
                        continue
                    if action == "send":
                        send(params["message"])
                    result: dict[str, object] = {"ok": True, "message": "probed", "data": {"params": params}}
                    if action == "bad-result":
                        result = {"message": "no ok here"}
                    send({"type": "action.result", "call_id": message["call_id"], "result": result})
                elif kind == "shutdown":
                    time.sleep(int(config.get("shutdown_delay_ms", 0)) / 1000.0)
                    stop.set()
                    break
        except ConnectionClosed:
            pass
        stop.set()
    record.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
