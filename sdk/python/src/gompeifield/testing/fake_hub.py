"""An in-process stand-in for gompeifieldd, for testing a tool without a real
hub. It serves the tool control channel (plain ws://) and an NT4 server,
speaks the same messages as the hub (api/openapi.yaml, WsClientMessage /
WsServerMessage), and records what the tool sends. Anything the tool does that
the real hub would refuse lands in `problems`.

    with FakeHub("tools/my-tool/gompeifield-tool.toml") as hub:
        tool = Tool(hub.environment(), manifest=hub.manifest_path)
        ...
        runner = threading.Thread(target=tool.run); runner.start()
        assert hub.wait_for_registration()
        assert hub.call_action("reset-counter").ok
        hub.shutdown(); runner.join()
        assert hub.problems == []
"""

from __future__ import annotations

import json
import secrets
import shutil
import socket
import tempfile
import threading
import time
from collections.abc import Callable
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

import ntcore
from websockets.exceptions import ConnectionClosed
from websockets.sync.server import ServerConnection, serve

from .._environment import Environment, LogLevel
from .._manifest import ManifestInfo

Json = dict[str, Any]

DEFAULT_FIELD: Json = {
    "version": 1,
    "field": {"season": 2026, "tag_layout": {"builtin": "2026-rebuilt-welded"}},
    "teams": [],
}


def wait_until(condition: Callable[[], bool], timeout: float = 5.0) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if condition():
            return True
        time.sleep(0.01)
    return condition()


@dataclass
class ActionReply:
    ok: bool
    message: str = ""
    data: Json = field(default_factory=dict)


@dataclass
class Heartbeat:
    status: str
    reason: str = ""


@dataclass
class LogEntry:
    level: str
    message: str
    fields: Json | None = None


def _free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return int(s.getsockname()[1])


class FakeHub:
    def __init__(
        self,
        manifest: str | Path,
        *,
        config: Json | None = None,
        field_config: Json | None = None,
        heartbeat_interval_ms: int = 200,
        data_dir: str | Path | None = None,
        log_level: LogLevel = LogLevel.DEBUG,
    ) -> None:
        self.manifest_path = Path(manifest)
        self._manifest = ManifestInfo.load(self.manifest_path)
        default = self.manifest_path.parent / "config.default.json"
        if config is not None:
            self._config: Json = config
        elif default.exists():
            self._config = json.loads(default.read_text())
        else:
            self._config = {}
        self._field: Json = field_config if field_config is not None else dict(DEFAULT_FIELD)
        self._version = 1
        self._interval = heartbeat_interval_ms
        self._log_level = log_level
        self._token = secrets.token_hex(16)
        self._owns_data = data_dir is None
        self._data_dir = Path(data_dir) if data_dir else Path(tempfile.mkdtemp(prefix="gf-fake-hub-"))

        self._cond = threading.Condition()
        self._ws: ServerConnection | None = None
        self._registered = False
        self._heartbeats: list[Heartbeat] = []
        self._logs: list[LogEntry] = []
        self._problems: list[str] = []
        self._calls: dict[str, ActionReply | None] = {}
        self._next_call = 1

        self._server = serve(self._serve, "127.0.0.1", 0, compression=None, max_size=None)
        self._port = int(self._server.socket.getsockname()[1])
        self._server_thread = threading.Thread(
            target=self._server.serve_forever, name="fake-hub", daemon=True
        )
        self._server_thread.start()

        self._nt_port = _free_port()
        self._nt = ntcore.NetworkTableInstance.create()
        self._nt.startServer("", "127.0.0.1", 0, self._nt_port)

    # Context manager
    def __enter__(self) -> FakeHub:
        return self

    def __exit__(self, *exc: object) -> None:
        self.close()

    def close(self) -> None:
        self._server.shutdown()
        self._server_thread.join(timeout=5)
        with self._cond:
            ws = self._ws
        if ws is not None:
            ws.close()  # pragma: no cover - only older websockets leave it open
        self._nt.stopServer()
        ntcore.NetworkTableInstance.destroy(self._nt)
        if self._owns_data:
            shutil.rmtree(self._data_dir, ignore_errors=True)

    # What a tool gets
    def environment(self) -> Environment:
        return Environment(
            hub_url=f"http://127.0.0.1:{self._port}",
            tool_id=self._manifest.id,
            token=self._token,
            nt_host="127.0.0.1",
            nt_port=self._nt_port,
            data_dir=self._data_dir,
            log_level=self._log_level,
        )

    @property
    def nt(self) -> ntcore.NetworkTableInstance:
        """The NT4 server the tool connects to, for subscribing in tests."""
        return self._nt

    # Driving the tool
    def wait_for_registration(self, timeout: float = 5.0) -> bool:
        with self._cond:
            return self._cond.wait_for(lambda: self._registered, timeout)

    def wait_for_disconnect(self, timeout: float = 5.0) -> bool:
        with self._cond:
            return self._cond.wait_for(lambda: self._ws is None, timeout)

    @property
    def connected(self) -> bool:
        with self._cond:
            return self._ws is not None

    @property
    def config_version(self) -> int:
        with self._cond:
            return self._version

    def set_config(self, config: Json) -> None:
        with self._cond:
            self._config = config
            self._version += 1
            if self._registered:
                self._send(self._configure_message())

    def set_field(self, field_config: Json) -> None:
        with self._cond:
            self._field = field_config
            if self._registered:
                self._send(self._configure_message())

    def call_action(self, action: str, params: Json | None = None, timeout: float = 5.0) -> ActionReply | None:
        with self._cond:
            if not self._registered or self._ws is None:
                return None
            call_id = f"call-{self._next_call}"
            self._next_call += 1
            self._calls[call_id] = None
            self._send({"type": "action.call", "call_id": call_id, "action": action, "params": params or {}})
            self._cond.wait_for(lambda: self._calls[call_id] is not None, timeout)
            return self._calls[call_id]

    def shutdown(self, deadline_ms: int = 5000) -> None:
        with self._cond:
            self._send({"type": "shutdown", "deadline_ms": deadline_ms})

    # What the tool sent
    @property
    def heartbeats(self) -> list[Heartbeat]:
        with self._cond:
            return list(self._heartbeats)

    @property
    def logs(self) -> list[LogEntry]:
        with self._cond:
            return list(self._logs)

    @property
    def problems(self) -> list[str]:
        """Contract violations: what the real hub would reject or warn about."""
        with self._cond:
            return list(self._problems)

    def wait_for_log(self, substring: str, timeout: float = 5.0) -> bool:
        with self._cond:
            return self._cond.wait_for(lambda: any(substring in line.message for line in self._logs), timeout)

    def wait_for_heartbeat(self, status: str, timeout: float = 5.0) -> bool:
        with self._cond:
            start = len(self._heartbeats)
            return self._cond.wait_for(
                lambda: any(b.status == status for b in self._heartbeats[start:]), timeout
            )

    # Server side
    def _send(self, message: Json) -> None:
        if self._ws is not None:
            try:
                self._ws.send(json.dumps(message))
            except ConnectionClosed:
                pass

    def _configure_message(self) -> Json:
        return {
            "type": "configure",
            "config": {"version": self._version, "config": self._config},
            "field": self._field,
        }

    def _problem(self, what: str) -> None:
        self._problems.append(what)

    def _serve(self, ws: ServerConnection) -> None:
        if ws.request is None or ws.request.headers.get("Authorization") != f"Bearer {self._token}":
            ws.close(1008, "bad token")
            return
        with self._cond:
            if self._ws is not None:
                self._problem("a second control channel while one is open")
                ws.close(1008, "already connected")
                return
            self._ws = ws
            self._registered = False
        try:
            for text in ws:
                with self._cond:
                    if isinstance(text, bytes):
                        self._problem("sent a binary message")
                        continue
                    try:
                        message = json.loads(text)
                    except ValueError:
                        self._problem("sent a message that isn't JSON")
                        continue
                    if not isinstance(message, dict):
                        self._problem("sent a JSON message that isn't an object")
                        continue
                    if not self._handle(ws, message):
                        break
                    self._cond.notify_all()
        except ConnectionClosed:
            pass
        finally:
            with self._cond:
                self._ws = None
                self._cond.notify_all()

    def _handle(self, ws: ServerConnection, message: Json) -> bool:
        kind = message.get("type", "")
        if kind == "register":
            if self._registered:
                self._problem("registered twice")
                return True
            for key in ("tool_id", "manifest_sha256", "sdk_version"):
                if not isinstance(message.get(key), str):
                    self._problem(f"register without a string {key}")
            if not isinstance(message.get("pid"), int):
                self._problem("register without an integer pid")
            if message.get("tool_id") != self._manifest.id:
                self._problem(f"register with tool_id {message.get('tool_id')!r} (the hub would close the channel)")
                ws.close(1008, "tool_id doesn't match")
                return False
            if message.get("manifest_sha256") != self._manifest.sha256:
                self._problem("register with a manifest_sha256 that doesn't match the manifest")
                ws.close(1008, "manifest_sha256 doesn't match")
                return False
            if message.get("sdk_version") != "1":
                self._problem("register with an unsupported sdk_version")
            self._registered = True
            self._send({"type": "registered", "heartbeat_interval_ms": self._interval})
            self._send(self._configure_message())
            return True
        if not self._registered:
            self._problem(f"sent {kind!r} before register (the hub would close the channel)")
            ws.close(1008, "send register first")
            return False
        if kind == "heartbeat":
            status = message.get("status", "")
            if status not in ("ok", "degraded", "error"):
                self._problem(f"heartbeat with status {status!r}")
            self._heartbeats.append(Heartbeat(str(status), str(message.get("reason", ""))))
        elif kind == "log":
            level = message.get("level", "")
            if level not in ("debug", "info", "warn", "error"):
                self._problem(f"log with level {level!r}")
            if not isinstance(message.get("message"), str):
                self._problem("log without a string message")
            if "fields" in message and not isinstance(message["fields"], dict):
                self._problem("log fields that aren't an object")
            self._logs.append(LogEntry(str(level), str(message.get("message", "")), message.get("fields")))
        elif kind == "action.result":
            call_id = message.get("call_id", "")
            if call_id not in self._calls or self._calls[call_id] is not None:
                self._problem(f"action.result for unknown call {call_id!r}")
                return True
            result = message.get("result")
            if not isinstance(result, dict) or not isinstance(result.get("ok"), bool):
                self._problem("action.result without result.ok")
                self._calls[call_id] = ActionReply(False)
                return True
            data = result.get("data", {})
            if not isinstance(data, dict):
                self._problem("action.result data that isn't an object")
                data = {}
            self._calls[call_id] = ActionReply(result["ok"], str(result.get("message", "")), data)
        else:
            self._problem(f"message of unknown type {kind!r}")
        return True
