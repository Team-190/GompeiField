"""The tool side of the GompeiField contract (docs/TOOL-SDK.md).

    tool = Tool.from_env()
    counter = tool.nt.publish_int("counter")

    @tool.on_configure
    def configure(config, field): ...

    @tool.action("reset-counter")
    def reset(params):
        return ActionResult.success("reset")

    @tool.every(0.1)
    def tick(): ...

    sys.exit(tool.run())

Threading: every callback (configure, actions, periodic work, shutdown) runs
on one SDK worker thread, one at a time, so a tool's own state needs no locks
as long as only callbacks touch it. Periodic work starts after the first
configure and stops when shutdown begins. A slow callback delays the others,
so hand long work to your own thread.
"""

from __future__ import annotations

import collections
import enum
import json
import os
import ssl
import sys
import threading
import time
from collections.abc import Callable
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

import ntcore
from websockets.exceptions import ConnectionClosed
from websockets.sync.client import ClientConnection, connect

from ._environment import Environment, LogLevel
from ._errors import EXIT_CONFIG_ERROR, EXIT_FAILURE, EXIT_OK, ConfigError, SdkError
from ._manifest import ManifestInfo
from .nt import Nt

SDK_VERSION = "1"  # contract major version

Json = dict[str, Any]


class Health(enum.Enum):
    OK = "ok"
    DEGRADED = "degraded"
    ERROR = "error"


@dataclass
class ActionResult:
    ok: bool = True
    message: str = ""
    data: Json = field(default_factory=dict)

    @classmethod
    def success(cls, message: str = "", data: Json | None = None) -> ActionResult:
        return cls(True, message, dict(data or {}))

    @classmethod
    def failure(cls, message: str) -> ActionResult:
        return cls(False, message, {})

    def to_json(self) -> Json:
        out: Json = {"ok": self.ok, "data": self.data if isinstance(self.data, dict) else {}}
        if self.message:
            out["message"] = self.message
        return out


class Logger:
    """Structured logs, shown in the dashboard and stored by the hub:
    tool.log.info("frame dropped", camera=2). Before the hub accepts the
    registration they're held and sent right after it does."""

    def __init__(self, sink: Callable[[LogLevel, str, Json], None]) -> None:
        self._sink = sink

    def log(self, level: LogLevel, message: str, **fields: Any) -> None:
        self._sink(level, message, fields)

    def debug(self, message: str, **fields: Any) -> None:
        self._sink(LogLevel.DEBUG, message, fields)

    def info(self, message: str, **fields: Any) -> None:
        self._sink(LogLevel.INFO, message, fields)

    def warn(self, message: str, **fields: Any) -> None:
        self._sink(LogLevel.WARN, message, fields)

    def error(self, message: str, **fields: Any) -> None:
        self._sink(LogLevel.ERROR, message, fields)


class Periodic:
    """Periodic work from Tool.every(); change its period from any thread."""

    def __init__(self, worker: _Worker, period: float, work: Callable[[], None]) -> None:
        self._worker = worker
        self.period = period
        self.work = work
        self.last = 0.0

    def set_period(self, seconds: float) -> None:
        if seconds <= 0:
            raise SdkError("the period must be positive")
        with self._worker.cond:
            self.period = seconds
            self._worker.cond.notify_all()


class _Worker:
    """One thread for every tool callback: queued tasks first, then periodic
    work that's due."""

    def __init__(self) -> None:
        self.cond = threading.Condition()
        self._tasks: collections.deque[Callable[[], None]] = collections.deque()
        self._periodic: list[Periodic] = []
        self._active = False
        self._first_tick = False
        self._stopping = False
        self._thread = threading.Thread(target=self._loop, name="gompeifield-worker", daemon=True)

    def start(self) -> None:
        self._thread.start()

    def post(self, task: Callable[[], None]) -> None:
        with self.cond:
            if not self._stopping:  # pragma: no branch - a guard, nothing posts after stop()
                self._tasks.append(task)
                self.cond.notify_all()

    def add(self, periodic: Periodic) -> None:
        with self.cond:
            periodic.last = time.monotonic() - periodic.period
            self._periodic.append(periodic)
            self.cond.notify_all()

    def set_active(self, active: bool) -> None:
        with self.cond:
            if active and not self._active:
                self._first_tick = True
            self._active = active
            self.cond.notify_all()

    def stop(self) -> None:
        """Runs what's queued (nothing more is accepted), then ends the thread."""
        with self.cond:
            self._stopping = True
            self._active = False
            self.cond.notify_all()
        on_worker = threading.current_thread() is self._thread
        if self._thread.is_alive() and not on_worker:  # pragma: no branch - a guard, no callback stops it
            self._thread.join()

    def _loop(self) -> None:
        with self.cond:
            while True:
                if self._tasks:
                    task = self._tasks.popleft()
                    self.cond.release()
                    try:
                        task()
                    finally:
                        self.cond.acquire()
                    continue
                if self._stopping:
                    return
                now = time.monotonic()
                if self._active and self._first_tick:
                    for p in self._periodic:
                        p.last = now - p.period  # start right after the first configure
                    self._first_tick = False
                due: Periodic | None = None
                next_at: float | None = None
                if self._active:
                    for p in self._periodic:
                        at = p.last + p.period
                        if at <= now:
                            # Fell behind by a whole period: skip ahead rather than burst.
                            p.last = now if at + p.period < now else at
                            due = p
                            break
                        next_at = at if next_at is None else min(next_at, at)
                if due is not None:
                    self.cond.release()
                    try:
                        due.work()
                    finally:
                        self.cond.acquire()
                    continue
                self.cond.wait(None if next_at is None else max(0.0, next_at - now))


class Tool:
    def __init__(
        self,
        environment: Environment,
        *,
        manifest: str | Path = "gompeifield-tool.toml",
        register_timeout: float = 10.0,
    ) -> None:
        """Raises SdkError if the environment or manifest is wrong. The hub
        starts each tool in its install directory, next to its manifest."""
        self._env = environment
        self._manifest = ManifestInfo.load(manifest)
        if self._manifest.id != environment.tool_id:
            raise SdkError(
                f"the manifest's tool.id is {self._manifest.id!r} but the hub launched "
                f"{environment.tool_id!r}"
            )
        self._register_timeout = register_timeout
        self._nt_instance = ntcore.NetworkTableInstance.create()
        self._nt = Nt(
            self._nt_instance, environment.tool_id, self._manifest.publishes, self._manifest.subscribes
        )
        self._log = Logger(self._emit_log)
        self._worker = _Worker()
        self._configure: Callable[[Json, Json], None] | None = None
        self._shutdown: Callable[[], None] | None = None
        self._actions: dict[str, Callable[[Json], Any]] = {}

        self._ws: ClientConnection | None = None
        self._send_lock = threading.Lock()
        self._registered = False
        self._closing = False
        self._held_logs: list[Json] = []
        self._ran = False

        self._health = (Health.OK, "")
        self._health_lock = threading.Lock()
        self._stop = threading.Event()
        self._exit_code = EXIT_OK
        self._exit_lock = threading.Lock()
        self._beat_stop = threading.Event()
        self._beats: threading.Thread | None = None

    @classmethod
    def from_env(cls, **kwargs: Any) -> Tool:
        return cls(Environment.from_env(), **kwargs)

    # Accessors
    @property
    def environment(self) -> Environment:
        return self._env

    @property
    def data_dir(self) -> Path:
        return self._env.data_dir

    @property
    def nt(self) -> Nt:
        return self._nt

    @property
    def log(self) -> Logger:
        return self._log

    # Registration of callbacks (each usable as a decorator)
    def on_configure(self, handler: Callable[[Json, Json], None]) -> Callable[[Json, Json], None]:
        """Called with the validated tool config and the field config, first
        after registering and again on every change. Raise ConfigError to exit 78."""
        self._configure = handler
        return handler

    def on_shutdown(self, handler: Callable[[], None]) -> Callable[[], None]:
        """Last callback before run() returns, on a hub shutdown or request_stop()."""
        self._shutdown = handler
        return handler

    def action(self, action_id: str, handler: Callable[[Json], Any] | None = None) -> Any:
        """Handler for an [[actions]] id from the manifest. It may return an
        ActionResult, a dict like {"ok": True, "message": ..., "data": {...}},
        or None (success). An exception becomes a failure with its message."""
        if action_id not in self._manifest.actions:
            raise SdkError(f"action {action_id!r} isn't in the manifest's [[actions]]")

        def register(fn: Callable[[Json], Any]) -> Callable[[Json], Any]:
            self._actions[action_id] = fn
            return fn

        return register(handler) if handler is not None else register

    def every(self, seconds: float, work: Callable[[], None] | None = None) -> Any:
        """Runs `work` every `seconds` on the worker thread. Returns a Periodic
        (as a decorator, the decorated name becomes the Periodic)."""
        if seconds <= 0:
            raise SdkError("every() needs a positive period")

        def register(fn: Callable[[], None]) -> Periodic:
            def guarded() -> None:
                try:
                    fn()
                except Exception as e:  # noqa: BLE001 - any failure here is a crash
                    self._emit_log(LogLevel.ERROR, f"periodic work failed: {e}", {})
                    self.request_stop(EXIT_FAILURE)

            periodic = Periodic(self._worker, seconds, guarded)
            self._worker.add(periodic)
            return periodic

        return register(work) if work is not None else register

    def set_health(self, health: Health, reason: str = "") -> None:
        """Reported with every heartbeat until changed."""
        with self._health_lock:
            self._health = (health, "" if health is Health.OK else reason)

    def request_stop(self, exit_code: int = EXIT_OK) -> None:
        """Ends run() with `exit_code`, from any thread (callbacks included)."""
        with self._exit_lock:
            if not self._stop.is_set():
                self._exit_code = exit_code
                self._stop.set()

    @property
    def stopping(self) -> bool:
        return self._stop.is_set()

    # Internals
    def _emit_log(self, level: LogLevel, message: str, fields: Json) -> None:
        if level < self._env.log_level:
            return
        line: Json = {"type": "log", "level": level.wire, "message": message}
        if fields:
            line["fields"] = fields
        with self._send_lock:
            if self._registered and self._ws is not None and not self._closing:
                self._send_locked(line)
            elif not self._ran or (self._ws is not None and not self._closing):
                self._held_logs.append(line)  # sent once registered
            else:
                print(f"[{level.wire}] {message}", file=sys.stderr, flush=True)

    def _send_locked(self, message: Json) -> bool:
        if self._ws is None:
            return False  # pragma: no cover - a guard, nothing sends before connecting
        try:
            self._ws.send(json.dumps(message, default=str))
            return True
        except (ConnectionClosed, OSError):
            return False

    def _send(self, message: Json) -> bool:
        with self._send_lock:
            return self._send_locked(message)

    def _fail(self, code: int, why: str) -> None:
        print(f"gompeifield-sdk: {why}", file=sys.stderr, flush=True)
        self.request_stop(code)

    def _heartbeat_loop(self, interval: float) -> None:
        while not self._beat_stop.is_set():
            with self._health_lock:
                health, reason = self._health
            beat: Json = {"type": "heartbeat", "status": health.value}
            if reason:
                beat["reason"] = reason
            self._send(beat)
            self._beat_stop.wait(interval)

    def _on_registered(self, message: Json) -> None:
        interval = float(message.get("heartbeat_interval_ms", 1000)) / 1000.0
        with self._send_lock:
            self._registered = True
            for line in self._held_logs:
                self._send_locked(line)
            self._held_logs.clear()
        self._beats = threading.Thread(
            target=self._heartbeat_loop, args=(interval,), name="gompeifield-heartbeat", daemon=True
        )
        self._beats.start()
        self._nt_instance.setServer(self._env.nt_host, self._env.nt_port)
        self._nt_instance.startClient4(self._env.tool_id)

    def _on_configure(self, message: Json) -> None:
        config = (message.get("config") or {}).get("config") or {}
        field_config = message.get("field") or {}

        def task() -> None:
            try:
                if self._configure is not None:
                    self._configure(config, field_config)
                self._worker.set_active(True)
            except ConfigError as e:
                self._emit_log(LogLevel.ERROR, f"can't run with this config: {e}", {})
                self.request_stop(EXIT_CONFIG_ERROR)
            except Exception as e:  # noqa: BLE001
                self._emit_log(LogLevel.ERROR, f"configure failed: {e}", {})
                self.request_stop(EXIT_FAILURE)

        self._worker.post(task)

    def _on_action_call(self, message: Json) -> None:
        call_id = str(message.get("call_id", ""))
        action = str(message.get("action", ""))
        params = message.get("params") or {}

        def task() -> None:
            handler = self._actions.get(action)
            if handler is None:
                result = ActionResult.failure(f"this tool has no handler for {action!r}")
            else:
                try:
                    result = _to_result(handler(params))
                except Exception as e:  # noqa: BLE001
                    result = ActionResult.failure(str(e))
            self._send({"type": "action.result", "call_id": call_id, "result": result.to_json()})

        self._worker.post(task)

    def _connect(self) -> bool:
        url = self._env.websocket_url
        context = None
        if url.startswith("wss://"):
            context = ssl.create_default_context(
                cafile=str(self._env.hub_ca) if self._env.hub_ca else None
            )
        try:
            # connect() is a context manager; entered here, exited in _teardown.
            ws = connect(
                url,
                ssl=context,
                additional_headers={"Authorization": f"Bearer {self._env.token}"},
                open_timeout=5,
                compression=None,
                max_size=None,
            ).__enter__()
        except (OSError, ssl.SSLError, Exception) as e:  # noqa: BLE001 - report any failure
            self._fail(EXIT_FAILURE, f"can't connect to the hub at {url}: {e}")
            return False
        with self._send_lock:
            self._ws = ws
        return True

    def run(self) -> int:
        """Connects, registers, then serves the hub until shutdown. Returns
        the process exit code: 0 after a shutdown, 78 after a ConfigError, 1 if
        the hub can't be reached, rejects the tool, or goes away, or a
        callback raises."""
        if self._ran:
            raise SdkError("Tool.run() can only be called once")
        self._ran = True
        self._worker.start()
        try:
            if not self._connect():
                self._print_held_logs()
                return self._exit_code
            assert self._ws is not None
            self._send(
                {
                    "type": "register",
                    "tool_id": self._env.tool_id,
                    "manifest_sha256": self._manifest.sha256,
                    "pid": os.getpid(),
                    "sdk_version": SDK_VERSION,
                    "streams": [],
                }
            )
            deadline = time.monotonic() + self._register_timeout
            registered = False
            while not self._stop.is_set():
                try:
                    text = self._ws.recv(timeout=0.1)
                except TimeoutError:
                    if not registered and time.monotonic() > deadline:
                        self._fail(EXIT_FAILURE, "the hub didn't accept the registration in time")
                    continue
                except ConnectionClosed as e:
                    if not self._stop.is_set():  # pragma: no branch - a race with request_stop()
                        reason = e.rcvd.reason if e.rcvd is not None else ""
                        self._fail(
                            EXIT_FAILURE,
                            "the hub closed the control channel" + (f": {reason}" if reason else ""),
                        )
                    break
                if isinstance(text, bytes):
                    continue
                try:
                    message = json.loads(text)
                except ValueError:
                    continue
                if not isinstance(message, dict):
                    continue
                kind = message.get("type")
                if kind == "registered":
                    registered = True
                    self._on_registered(message)
                elif kind == "configure":
                    self._on_configure(message)
                elif kind == "action.call":
                    self._on_action_call(message)
                elif kind == "shutdown":
                    self.request_stop(EXIT_OK)
                # "event" and anything newer: not for tools (yet).
        finally:
            self._teardown()
        return self._exit_code

    def _print_held_logs(self) -> None:
        with self._send_lock:
            for line in self._held_logs:
                print(f"[{line['level']}] {line['message']}", file=sys.stderr, flush=True)
            self._held_logs.clear()

    def _teardown(self) -> None:
        # No more periodic work, then on_shutdown after whatever is queued,
        # then flush NT and say goodbye.
        self._worker.set_active(False)

        def shutdown_task() -> None:
            if self._shutdown is not None:
                try:
                    self._shutdown()
                except Exception as e:  # noqa: BLE001
                    self._emit_log(LogLevel.ERROR, f"shutdown handler failed: {e}", {})

        self._worker.post(shutdown_task)
        self._worker.stop()
        self._beat_stop.set()
        if self._beats is not None:
            self._beats.join()
        self._nt_instance.flush()
        self._nt_instance.stopClient()
        with self._send_lock:
            self._closing = True
            ws = self._ws
        if not self._registered:
            self._print_held_logs()
        if ws is not None:
            ws.__exit__(None, None, None)
        ntcore.NetworkTableInstance.destroy(self._nt_instance)


def _to_result(value: Any) -> ActionResult:
    if value is None:
        return ActionResult.success()
    if isinstance(value, ActionResult):
        return value
    if isinstance(value, dict):
        return ActionResult(
            bool(value.get("ok", True)), str(value.get("message", "")), dict(value.get("data") or {})
        )
    raise SdkError(f"an action handler returned {type(value).__name__}; return an ActionResult or dict")
