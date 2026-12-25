"""Fixtures for the conformance tests (see README.md here).

Set by ctest (tests/conformance/CMakeLists.txt):
  GF_GOMPEIFIELDD      the hub
  GF_FAKE_HUB_DRIVER   the C++ SDK's FakeHub behind a line protocol
  GF_SDK_PYTHON_SRC    the Python SDK, for its FakeHub
"""

from __future__ import annotations

import json
import os
import shutil
import socket
import ssl
import stat
import subprocess
import sys
import time
from collections.abc import Iterator
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE))
if os.environ.get("GF_SDK_PYTHON_SRC"):
    sys.path.insert(0, os.environ["GF_SDK_PYTHON_SRC"])

from openapi import Coverage, Spec  # noqa: E402

PASSWORD = "conformance-password"

# Messages a tool might send that break WsClientMessage, with the warning the
# real hub puts in the tool's log for each. Both FakeHubs must report every
# one of them in `problems` too.
FORBIDDEN: list[tuple[dict, str]] = [
    ({"type": "heartbeat", "status": "fine"}, "heartbeat with an unknown status"),
    ({"type": "heartbeat"}, "heartbeat with an unknown status"),
    ({"type": "log", "level": "loud", "message": "x"}, "unknown level 'loud' (kept as info)"),
    ({"type": "log", "message": "x"}, "log message without a level"),
    ({"type": "log", "level": "info"}, "log message without a string 'message'"),
    ({"type": "log", "level": "info", "message": "x", "fields": "x"}, "'fields' that isn't an object"),
    ({"type": "action.result", "call_id": "1"}, "ignored an action result for call '1'"),
    ({"type": "dance"}, "ignored a message of unknown type 'dance'"),
]


def free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return int(s.getsockname()[1])


def wait_for(condition, timeout: float = 20.0, what: str = "condition") -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if condition():
            return
        time.sleep(0.05)
    raise AssertionError(f"timed out waiting for {what}")


def required_env(name: str) -> str:
    value = os.environ.get(name, "")
    if not value:
        pytest.skip(f"{name} isn't set (run through ctest)")
    return value


@pytest.fixture(scope="session")
def spec() -> Spec:
    return Spec(ROOT / "api" / "openapi.yaml")


@pytest.fixture(scope="session")
def coverage() -> Coverage:
    return Coverage()


def install_probe(tools_dir: Path) -> Path:
    """Copies spec-probe into tools_dir with a launcher for this Python."""
    target = tools_dir / "spec-probe"
    shutil.copytree(HERE / "spec-probe", target)
    launcher = target / "bin" / "spec-probe"
    launcher.parent.mkdir()
    launcher.write_text(
        "#!/bin/sh\n"
        f'exec "{sys.executable}" -u "{HERE / "spec_probe.py"}" "$(dirname "$0")/../gompeifield-tool.toml" "$@"\n'
    )
    launcher.chmod(launcher.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    return target


def probe_bundle(probe_dir: Path, version: str, tool_id: str = "spec-probe") -> bytes:
    """A .gftool of the installed probe, at another version or id. Made with
    Python's zipfile, so the hub reads a zip it didn't write itself."""
    import io
    import zipfile

    out = io.BytesIO()
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        for path in sorted(probe_dir.rglob("*")):
            if not path.is_file():
                continue
            name = path.relative_to(probe_dir).as_posix()
            data = path.read_bytes()
            if name == "gompeifield-tool.toml":
                text = data.decode()
                text = text.replace('version     = "0.1.0"', f'version     = "{version}"', 1)
                text = text.replace('id          = "spec-probe"', f'id          = "{tool_id}"', 1)
                data = text.encode()
            info = zipfile.ZipInfo(name, date_time=(2000, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = (path.stat().st_mode & 0xFFFF) << 16
            info.create_system = 3  # Unix, so the mode above counts
            z.writestr(info, data)
    return out.getvalue()


def read_record(data_dir: Path) -> list[dict]:
    path = data_dir / "probe-record.jsonl"
    if not path.exists():
        return []
    return [json.loads(line) for line in path.read_text().splitlines() if line.strip()]


class RealHub:
    def __init__(self, work: Path) -> None:
        self.daemon = required_env("GF_GOMPEIFIELDD")
        self.work = work
        self.tools = work / "tools"
        self.tools.mkdir()
        self.probe = install_probe(self.tools)
        self.data = work / "data"
        self.http_port = free_port()
        self.nt_port = free_port()
        subprocess.run(
            [self.daemon, "set-password", "--data-dir", str(self.data), "--iterations", "1000"],
            input=PASSWORD + "\n", text=True, check=True, capture_output=True,
        )
        self.log = (work / "hub.log").open("w")
        self.ready = work / "ready.json"
        self.process = subprocess.Popen(
            [
                self.daemon, "run", "--tools-dir", str(self.tools), "--data-dir", str(self.data),
                "--bind", "127.0.0.1", "--http-port", str(self.http_port), "--nt-port", str(self.nt_port),
                "--ready-file", str(self.ready), "--no-mdns",
                "--heartbeat-interval-ms", "200", "--backoff-initial-ms", "200",
                "--action-timeout-ms", "1500", "--failed-login-delay-ms", "0",
            ],
            stdout=self.log, stderr=subprocess.STDOUT,
        )
        wait_for(self.ready.exists, what="the hub's ready file")
        self.context = ssl.create_default_context(cafile=str(self.data / "tls" / "cert.pem"))
        self.context.check_hostname = False

    @property
    def probe_data(self) -> Path:
        return self.data / "tools" / "spec-probe" / "data"

    def call_action(self, action: str, params: dict) -> dict:
        """Logs in and calls a tool action, for tests that only need the probe to act."""
        import http.client

        def post(path: str, body: dict, cookie: str = "") -> http.client.HTTPResponse:
            c = http.client.HTTPSConnection("127.0.0.1", self.http_port, context=self.context, timeout=15)
            headers = {"Content-Type": "application/json", **({"Cookie": cookie} if cookie else {})}
            c.request("POST", path, body=json.dumps(body), headers=headers)
            return c.getresponse()

        login = post("/api/v1/session", {"password": PASSWORD})
        assert login.status == 204
        cookie = login.headers["Set-Cookie"].split(";", 1)[0]
        reply = post(f"/api/v1/tools/spec-probe/actions/{action}", params, cookie)
        assert reply.status == 200, reply.read()
        return json.loads(reply.read())

    def close(self) -> None:
        self.process.terminate()
        try:
            self.process.wait(timeout=30)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait()
        self.log.close()


@pytest.fixture(scope="module")
def real_hub(tmp_path_factory: pytest.TempPathFactory) -> Iterator[RealHub]:
    hub = RealHub(tmp_path_factory.mktemp("real-hub"))
    try:
        yield hub
    finally:
        hub.close()
        if hub.process.returncode not in (0, None):
            print((hub.work / "hub.log").read_text()[-4000:])
