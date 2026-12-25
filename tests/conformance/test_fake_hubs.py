"""Both SDKs' FakeHubs against api/openapi.yaml and against the real hub.

Tool authors test with a FakeHub, so a fake that drifts from the hub lets a
tool pass its tests and then fail under gompeifieldd. Each fake runs the same
probe tool the real hub runs (test_real_hub.py), and must:
  - accept the smallest register the spec allows, with no problems
  - send only messages that match WsServerMessage, shaped like the real hub's
  - deliver actions, config and field changes, and shutdown
  - report a problem for every message the spec forbids (FORBIDDEN, in
    conftest.py; the real hub warns about each one)
"""

from __future__ import annotations

import json
import os
import subprocess
from pathlib import Path
from typing import Any

import pytest
from conftest import FORBIDDEN, RealHub, install_probe, read_record, required_env, wait_for
from openapi import Spec

class PythonFake:
    name = "python"

    def __init__(self, manifest: Path) -> None:
        from gompeifield.testing import FakeHub

        self.hub = FakeHub(manifest)

    def env(self) -> dict[str, str]:
        e = self.hub.environment()
        return {
            "GOMPEIFIELD_HUB_URL": e.hub_url,
            "GOMPEIFIELD_TOOL_ID": e.tool_id,
            "GOMPEIFIELD_TOKEN": e.token,
            "GOMPEIFIELD_NT_SERVER": f"{e.nt_host}:{e.nt_port}",
            "GOMPEIFIELD_DATA_DIR": str(e.data_dir),
            "GOMPEIFIELD_LOG_LEVEL": e.log_level.wire,
        }

    def wait_registration(self) -> bool:
        return self.hub.wait_for_registration()

    def set_config(self, config: dict) -> None:
        self.hub.set_config(config)

    def set_field(self, field: dict) -> None:
        self.hub.set_field(field)

    def call_action(self, action: str, params: dict) -> dict | None:
        reply = self.hub.call_action(action, params)
        return None if reply is None else {"ok": reply.ok, "message": reply.message, "data": reply.data}

    def shutdown(self) -> None:
        self.hub.shutdown()

    def wait_disconnect(self) -> bool:
        return self.hub.wait_for_disconnect()

    def report(self) -> dict[str, Any]:
        return {
            "problems": list(self.hub.problems),
            "logs": [{"level": l.level, "message": l.message, "fields": l.fields} for l in self.hub.logs],
            "heartbeats": [h.status for h in self.hub.heartbeats],
        }

    def close(self) -> None:
        self.hub.close()


class CppFake:
    name = "cpp"

    def __init__(self, manifest: Path) -> None:
        self.process = subprocess.Popen(
            [required_env("GF_FAKE_HUB_DRIVER"), str(manifest)],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True,
        )
        self._env = self._read()["env"]

    def _read(self) -> dict:
        line = self.process.stdout.readline()
        assert line, f"gf_fake_hub_driver exited ({self.process.poll()})"
        return json.loads(line)

    def _cmd(self, cmd: str, **args: Any) -> dict:
        self.process.stdin.write(json.dumps({"cmd": cmd, **args}) + "\n")
        self.process.stdin.flush()
        return self._read()

    def env(self) -> dict[str, str]:
        return dict(self._env)

    def wait_registration(self) -> bool:
        return self._cmd("wait_registration")["ok"]

    def set_config(self, config: dict) -> None:
        self._cmd("set_config", config=config)

    def set_field(self, field: dict) -> None:
        self._cmd("set_field", field=field)

    def call_action(self, action: str, params: dict) -> dict | None:
        return self._cmd("call_action", action=action, params=params)["reply"]

    def shutdown(self) -> None:
        self._cmd("shutdown")

    def wait_disconnect(self) -> bool:
        return self._cmd("wait_disconnect")["ok"]

    def report(self) -> dict[str, Any]:
        return self._cmd("report")

    def close(self) -> None:
        if self.process.poll() is None:
            self.process.stdin.write(json.dumps({"cmd": "quit"}) + "\n")
            self.process.stdin.close()
            self.process.wait(timeout=10)


@pytest.fixture(params=[PythonFake, CppFake], ids=["python", "cpp"])
def fake(request: pytest.FixtureRequest, tmp_path: Path):
    probe = install_probe(tmp_path)
    hub = request.param(probe / "gompeifield-tool.toml")
    hub.probe = probe
    yield hub
    hub.close()


def start_probe(fake) -> subprocess.Popen:
    env = {"PATH": os.environ.get("PATH", ""), **fake.env()}
    return subprocess.Popen([str(fake.probe / "bin" / "spec-probe")], env=env)


def shape(value: Any) -> Any:
    """The structure of a message: keys and JSON types, not values."""
    if isinstance(value, dict):
        return {k: shape(v) for k, v in sorted(value.items())}
    if isinstance(value, list):
        return "array"
    if isinstance(value, bool):
        return "boolean"
    if isinstance(value, (int, float)):
        return "number"
    return "null" if value is None else "string"


def test_fake_hub_behaves_like_the_spec(fake, spec: Spec) -> None:
    probe = start_probe(fake)
    try:
        assert fake.wait_registration(), f"{fake.name}: the probe never registered"
        wait_for(lambda: "ok" in fake.report()["heartbeats"], what="a heartbeat")
        wait_for(lambda: any(l["message"] == "probe up" for l in fake.report()["logs"]), what="the probe's log")
        assert fake.report()["problems"] == [], "the smallest valid register and messages are fine"

        reply = fake.call_action("probe", {"n": 3})
        assert reply == {"ok": True, "message": "probed", "data": {"params": {"n": 3}}}

        fake.set_config({"level": 2})
        fake.set_field({"version": 2, "field": {"season": 2026}, "teams": []})

        for message, _ in FORBIDDEN:
            assert spec.component_errors("WsClientMessage", message), f"{message} should break the spec"
            before = len(fake.report()["problems"])
            assert fake.call_action("send", {"message": message})["ok"]
            wait_for(lambda: len(fake.report()["problems"]) > before,
                     what=f"{fake.name} to report {message}", timeout=5)

        fake.shutdown()
        assert probe.wait(timeout=10) == 0
        assert fake.wait_disconnect()
    finally:
        if probe.poll() is None:
            probe.kill()
            probe.wait()

    record = read_record(Path(fake.env()["GOMPEIFIELD_DATA_DIR"]))
    for message in record:
        assert not spec.component_errors("WsServerMessage", message), f"{fake.name} sent {message}"
    kinds = [m["type"] for m in record]
    assert kinds[:2] == ["registered", "configure"], kinds
    assert kinds[-1] == "shutdown", kinds
    configures = [m for m in record if m["type"] == "configure"]
    assert [m["config"]["version"] for m in configures][-2:] == [2, 2]
    assert configures[-2]["config"]["config"] == {"level": 2}
    assert configures[-1]["field"]["version"] == 2


def test_fake_hub_messages_are_shaped_like_the_real_hubs(fake, real_hub: RealHub) -> None:
    """Same keys and types as gompeifieldd sends, for registered, configure
    and action.call."""
    wait_for(lambda: {"registered", "configure"} <= {m["type"] for m in read_record(real_hub.probe_data)},
             what="the real hub to configure the probe")
    real_hub.call_action("probe", {"n": 1})
    probe = start_probe(fake)
    try:
        assert fake.wait_registration()
        fake.call_action("probe", {"n": 1})
        fake.shutdown()
        probe.wait(timeout=10)
    finally:
        if probe.poll() is None:
            probe.kill()
            probe.wait()

    def shapes(record: list[dict]) -> dict[str, Any]:
        out: dict[str, Any] = {}
        for m in record:
            s = shape(m)
            if m["type"] == "configure":
                # The tool's config and the field are free-form here.
                s["config"]["config"] = s["field"] = "object"
            if m["type"] == "action.call":
                s["params"] = "object"
            out.setdefault(m["type"], s)
        return out

    real = shapes(read_record(real_hub.probe_data))
    fake_shapes = shapes(read_record(Path(fake.env()["GOMPEIFIELD_DATA_DIR"])))
    assert {"registered", "configure", "action.call"} <= real.keys() & fake_shapes.keys()
    for kind in sorted(real.keys() & fake_shapes.keys()):
        assert fake_shapes[kind] == real[kind], f"{fake.name} {kind}"
