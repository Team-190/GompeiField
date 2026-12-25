"""The real gompeifieldd against api/openapi.yaml.

Every response the tests get goes through Spec.check_response, so each check
here is twofold: the hub does what the test asks for, and what it sends back
is what the spec says it sends. The last test checks that every status the
spec documents for an operation was seen at least once.
"""

from __future__ import annotations

import http.client
import json
import threading
from collections.abc import Iterator
from dataclasses import dataclass
from typing import Any

import pytest
from conftest import FORBIDDEN, PASSWORD, RealHub, probe_bundle, read_record, wait_for
from openapi import Coverage, Spec
from websockets.exceptions import ConnectionClosed, InvalidStatus
from websockets.sync.client import connect

# Statuses the spec lists that these tests don't reach: operationId -> statuses.
NOT_EXERCISED: dict[str, set[str]] = {}


@dataclass
class Reply:
    status: int
    headers: http.client.HTTPMessage
    body: bytes

    def json(self) -> Any:
        return json.loads(self.body)


class Client:
    def __init__(self, hub: RealHub, spec: Spec, coverage: Coverage) -> None:
        self.hub, self.spec, self.coverage = hub, spec, coverage
        self.cookie = ""

    def request(self, method: str, path: str, body: Any = None, headers: dict[str, str] | None = None,
                raw: bytes | None = None) -> Reply:
        connection = http.client.HTTPSConnection("127.0.0.1", self.hub.http_port, context=self.hub.context, timeout=15)
        sent = dict(headers or {})
        data = raw
        if body is not None:
            data = json.dumps(body).encode()
        if data is not None:
            sent.setdefault("Content-Type", "application/json")
        if self.cookie:
            sent["Cookie"] = self.cookie
        connection.request(method, path, body=data, headers=sent)
        response = connection.getresponse()
        reply = Reply(response.status, response.headers, response.read())
        connection.close()
        op, problems = self.spec.check_response(
            method, path, reply.status, reply.headers.get("Content-Type", ""), reply.body
        )
        assert not problems, "\n".join(problems)
        assert op is not None
        self.coverage.add(op.operation_id, reply.status)
        return reply

    def expect(self, status: int, method: str, path: str, **kwargs: Any) -> Reply:
        reply = self.request(method, path, **kwargs)
        assert reply.status == status, f"{method} {path}: {reply.status} {reply.body[:300]!r}"
        return reply

    def login(self) -> None:
        reply = self.expect(204, "POST", "/api/v1/session", body={"password": PASSWORD})
        cookie = reply.headers.get("Set-Cookie", "")
        assert cookie.startswith("gf_session="), cookie
        self.cookie = cookie.split(";", 1)[0]

    def state(self, tool: str = "spec-probe") -> str:
        return self.expect(200, "GET", f"/api/v1/tools/{tool}").json()["state"]

    def wait_state(self, want: str, tool: str = "spec-probe") -> None:
        wait_for(lambda: self.state(tool) == want, what=f"{tool} to be {want}")


@pytest.fixture(scope="module")
def client(real_hub: RealHub, spec: Spec, coverage: Coverage) -> Client:
    c = Client(real_hub, spec, coverage)
    c.wait_state("running")
    return c


@pytest.fixture(scope="module")
def anonymous(real_hub: RealHub, spec: Spec, coverage: Coverage) -> Client:
    return Client(real_hub, spec, coverage)


class Events:
    """A dashboard's WebSocket: every message checked against WsServerMessage."""

    def __init__(self, hub: RealHub, spec: Spec) -> None:
        self.spec = spec
        self.messages: list[dict] = []
        self.problems: list[str] = []
        self.url = f"wss://127.0.0.1:{hub.http_port}/api/v1/ws"
        self.context = hub.context
        self.ws = None
        self.thread = threading.Thread(target=self._read, daemon=True)
        self.thread.start()
        wait_for(lambda: self.ws is not None, what="the dashboard WebSocket")

    def _read(self) -> None:
        with connect(self.url, ssl=self.context, compression=None) as ws:
            self.ws = ws
            try:
                for text in ws:
                    message = json.loads(text)
                    self.messages.append(message)
                    self.problems += [f"{message}: {e}" for e in self.spec.component_errors("WsServerMessage", message)]
            except ConnectionClosed:
                pass

    def close(self) -> None:
        self.ws.close()
        self.thread.join(timeout=5)


@pytest.fixture(scope="module")
def events(real_hub: RealHub, spec: Spec) -> Iterator[Events]:
    e = Events(real_hub, spec)
    yield e
    e.close()


def test_hub_and_session(client: Client, anonymous: Client) -> None:
    info = client.expect(200, "GET", "/api/v1/hub").json()
    assert info["tls"]["enabled"] is True
    session = anonymous.expect(200, "GET", "/api/v1/session").json()
    assert session == {"authenticated": False, "password_set": True}
    anonymous.expect(401, "POST", "/api/v1/session", body={"password": "wrong"})
    client.login()
    assert client.expect(200, "GET", "/api/v1/session").json()["authenticated"] is True


def test_tools(client: Client, events: Events) -> None:
    tools = client.expect(200, "GET", "/api/v1/tools").json()
    assert [t["id"] for t in tools] == ["spec-probe"]
    detail = client.expect(200, "GET", "/api/v1/tools/spec-probe").json()
    assert detail["manifest"]["tool"]["id"] == "spec-probe"
    client.expect(404, "GET", "/api/v1/tools/no-such-tool")
    assert client.expect(200, "GET", "/api/v1/tools/spec-probe/config/schema").json()["title"] == "spec-probe config"
    client.expect(404, "GET", "/api/v1/tools/no-such-tool/config/schema")
    client.expect(404, "GET", "/api/v1/tools/no-such-tool/config")


def test_tool_config(client: Client, anonymous: Client, real_hub: RealHub) -> None:
    current = client.expect(200, "GET", "/api/v1/tools/spec-probe/config").json()
    assert current["config"] == {"level": 1}
    version = current["version"]
    anonymous.expect(401, "PUT", "/api/v1/tools/spec-probe/config", body={"level": 2})
    client.expect(404, "PUT", "/api/v1/tools/no-such-tool/config", body={"level": 2})
    client.expect(412, "PUT", "/api/v1/tools/spec-probe/config", body={"level": 2},
                  headers={"If-Match": str(version + 5)})
    problem = client.expect(422, "PUT", "/api/v1/tools/spec-probe/config", body={"level": 99}).json()
    assert problem["errors"][0]["path"] == "/level"
    updated = client.expect(200, "PUT", "/api/v1/tools/spec-probe/config", body={"level": 2},
                            headers={"If-Match": str(version)}).json()
    assert updated == {"version": version + 1, "config": {"level": 2}}
    # The running probe is sent the new version too.
    wait_for(lambda: any(m["type"] == "configure" and m["config"]["version"] == version + 1
                         for m in read_record(real_hub.probe_data)), what="the new config at the probe")


def test_actions(client: Client, anonymous: Client) -> None:
    result = client.expect(200, "POST", "/api/v1/tools/spec-probe/actions/probe", body={"n": 3}).json()
    assert result == {"ok": True, "message": "probed", "data": {"params": {"n": 3}}}
    anonymous.expect(401, "POST", "/api/v1/tools/spec-probe/actions/probe", body={"n": 3})
    client.expect(404, "POST", "/api/v1/tools/spec-probe/actions/no-such-action", body={})
    client.expect(404, "POST", "/api/v1/tools/no-such-tool/actions/probe", body={})
    client.expect(422, "POST", "/api/v1/tools/spec-probe/actions/probe", body={"n": -1})
    client.expect(504, "POST", "/api/v1/tools/spec-probe/actions/hang")
    # A malformed answer from the tool isn't passed on as if it were a result.
    client.expect(502, "POST", "/api/v1/tools/spec-probe/actions/bad-result")
    logs = client.expect(200, "GET", "/api/v1/tools/spec-probe/logs?level=warn").json()
    assert any("has no boolean 'ok'" in line["message"] for line in logs)


def test_messages_the_spec_forbids_are_noted(client: Client, spec: Spec) -> None:
    """Whether the hub ignores a bad message or keeps what it can, it says so
    in the tool's log (the dashboard shows it), as the fake hubs do."""
    for message, note in FORBIDDEN:
        assert spec.component_errors("WsClientMessage", message), f"{message} should break the spec"

        def notes() -> int:
            logs = client.expect(200, "GET", "/api/v1/tools/spec-probe/logs?level=warn&limit=10000").json()
            return sum(note in line["message"] for line in logs)

        before = notes()
        client.expect(200, "POST", "/api/v1/tools/spec-probe/actions/send", body={"message": message})
        wait_for(lambda: notes() > before, what=f"a warning for {message}: {note}")
    assert client.state() == "running"


def test_logs(client: Client) -> None:
    logs = client.expect(200, "GET", "/api/v1/tools/spec-probe/logs?limit=1000").json()
    probe_up = [line for line in logs if line["message"] == "probe up"]
    assert probe_up and probe_up[0]["stream"] == "sdk" and probe_up[0]["fields"] == {"probe": True}
    client.expect(200, "GET", "/api/v1/tools/spec-probe/logs?since=2000-01-01T00:00:00Z&level=info&limit=5")
    client.expect(400, "GET", "/api/v1/tools/spec-probe/logs?since=yesterday")
    client.expect(404, "GET", "/api/v1/tools/no-such-tool/logs")


def test_lifecycle(client: Client, anonymous: Client, real_hub: RealHub) -> None:
    anonymous.expect(401, "POST", "/api/v1/tools/spec-probe/stop")
    client.expect(404, "POST", "/api/v1/tools/no-such-tool/stop")
    client.expect(202, "POST", "/api/v1/tools/spec-probe/stop")
    client.wait_state("stopped")
    # A stopped tool can't answer.
    client.expect(409, "POST", "/api/v1/tools/spec-probe/actions/probe", body={"n": 1})
    client.expect(202, "POST", "/api/v1/tools/spec-probe/disable")
    client.wait_state("disabled")
    client.expect(409, "POST", "/api/v1/tools/spec-probe/start")
    client.expect(202, "POST", "/api/v1/tools/spec-probe/enable")
    client.expect(202, "POST", "/api/v1/tools/spec-probe/start")
    client.wait_state("running")
    pid = client.expect(200, "GET", "/api/v1/tools/spec-probe").json()["pid"]
    client.expect(202, "POST", "/api/v1/tools/spec-probe/restart")
    wait_for(lambda: (d := client.expect(200, "GET", "/api/v1/tools/spec-probe").json())["state"] == "running"
             and d["pid"] != pid, what="a restarted probe")


def test_field(client: Client, anonymous: Client) -> None:
    schema = client.expect(200, "GET", "/api/v1/field/schema").json()
    assert schema.get("$schema", "").startswith("https://json-schema.org/")
    field = client.expect(200, "GET", "/api/v1/field").json()
    anonymous.expect(401, "PUT", "/api/v1/field", body=field)
    client.expect(409, "PUT", "/api/v1/field", body=field)  # same version: someone else's change wins
    bad = dict(field, version=field["version"] + 1, teams="none")
    client.expect(422, "PUT", "/api/v1/field", body=bad)
    new = dict(field, version=field["version"] + 1)
    assert client.expect(200, "PUT", "/api/v1/field", body=new).json()["version"] == new["version"]


def test_recording(client: Client, anonymous: Client) -> None:
    assert client.expect(200, "GET", "/api/v1/recording").json() == {"active": False, "file": None}
    anonymous.expect(401, "POST", "/api/v1/recording/start")
    anonymous.expect(401, "POST", "/api/v1/recording/stop")
    started = client.expect(200, "POST", "/api/v1/recording/start").json()
    assert started["active"] is True and started["file"]
    client.expect(409, "POST", "/api/v1/recording/start")
    stopped = client.expect(200, "POST", "/api/v1/recording/stop").json()
    assert stopped["active"] is False


def test_websocket_refuses_a_bad_token(real_hub: RealHub) -> None:
    with pytest.raises(InvalidStatus) as caught:
        connect(f"wss://127.0.0.1:{real_hub.http_port}/api/v1/ws", ssl=real_hub.context,
                additional_headers={"Authorization": "Bearer not-a-token"}, compression=None)
    response = caught.value.response
    assert response.status_code == 401
    # The refusal is a problem+json like any other error.
    assert response.headers.get("Content-Type", "").startswith("application/problem+json")


def test_logout(client: Client) -> None:
    client.expect(204, "DELETE", "/api/v1/session")
    cookie, client.cookie = client.cookie, ""
    assert client.expect(200, "GET", "/api/v1/session").json()["authenticated"] is False
    client.cookie = cookie
    client.login()


def detail(client: Client, tool: str = "spec-probe") -> dict:
    return client.expect(200, "GET", f"/api/v1/tools/{tool}").json()


def wait_version(client: Client, version: str, source: str, tool: str = "spec-probe") -> None:
    wait_for(lambda: (d := detail(client, tool))["version"] == version and d["source"] == source
             and d["state"] == "running", what=f"{tool} {version} ({source}) running")


def test_bundle_install_upgrade_rollback_and_remove(client: Client, anonymous: Client,
                                                    real_hub: RealHub) -> None:
    octet = {"Content-Type": "application/octet-stream"}
    bundle = probe_bundle(real_hub.probe, "0.2.0")
    # Refusals first: nothing changes.
    anonymous.expect(401, "POST", "/api/v1/tools", raw=bundle, headers=octet)
    client.expect(415, "POST", "/api/v1/tools", raw=bundle, headers={"Content-Type": "text/plain"})
    client.expect(400, "POST", "/api/v1/tools", raw=b"", headers=octet)
    problem = client.expect(422, "POST", "/api/v1/tools", raw=b"not a zip", headers=octet).json()
    assert "not a zip" in problem["errors"][0]["message"]
    # Too large: the hub answers from Content-Length, before any body.
    connection = http.client.HTTPSConnection("127.0.0.1", real_hub.http_port, context=real_hub.context)
    connection.putrequest("POST", "/api/v1/tools")
    connection.putheader("Content-Type", "application/octet-stream")
    connection.putheader("Content-Length", str(1 << 40))
    connection.putheader("Cookie", client.cookie)
    connection.endheaders()
    response = connection.getresponse()
    body = response.read()
    connection.close()
    _, problems = client.spec.check_response("POST", "/api/v1/tools", response.status,
                                             response.headers.get("Content-Type", ""), body)
    assert response.status == 413 and not problems, (response.status, problems)
    client.coverage.add("installTool", 413)
    # spec-probe is in a tools dir: there's no bundle to roll back or remove.
    client.expect(409, "POST", "/api/v1/tools/spec-probe/rollback")
    client.expect(409, "DELETE", "/api/v1/tools/spec-probe")
    for verb, path in [("POST", "/api/v1/tools/no-such-tool/rollback"), ("DELETE", "/api/v1/tools/no-such-tool")]:
        client.expect(404, verb, path)
        anonymous.expect(401, verb, path)

    # The bundle overrides the tools-dir copy...
    result = client.expect(202, "POST", "/api/v1/tools", raw=bundle, headers=octet).json()
    assert result["version"] == "0.2.0" and result["replaces"] == "0.1.0"
    wait_version(client, "0.2.0", "bundle")
    # ...a rollback goes back to that copy...
    client.expect(202, "POST", "/api/v1/tools/spec-probe/rollback")
    wait_version(client, "0.1.0", "folder")
    assert detail(client)["last_rollback"]["automatic"] is False
    # ...and so does removing the bundle.
    client.expect(202, "POST", "/api/v1/tools", raw=bundle, headers=octet)
    wait_version(client, "0.2.0", "bundle")
    client.expect(202, "DELETE", "/api/v1/tools/spec-probe")
    wait_version(client, "0.1.0", "folder")

    # A tool that's only a bundle is removed outright.
    other = probe_bundle(real_hub.probe, "1.0.0", tool_id="spec-probe-two")
    assert client.expect(202, "POST", "/api/v1/tools", raw=other, headers=octet).json()["replaces"] is None
    wait_version(client, "1.0.0", "bundle", tool="spec-probe-two")
    client.expect(204, "DELETE", "/api/v1/tools/spec-probe-two")
    wait_for(lambda: client.request("GET", "/api/v1/tools/spec-probe-two").status == 404,
             what="spec-probe-two to go")


def test_changes_wait_while_an_upgrade_is_under_way(client: Client, real_hub: RealHub) -> None:
    """409: the probe takes 1.5 s to stop, and the upgrade waits for it."""
    octet = {"Content-Type": "application/octet-stream"}
    before = client.expect(200, "GET", "/api/v1/tools/spec-probe/config").json()["config"]
    client.expect(200, "PUT", "/api/v1/tools/spec-probe/config", body=dict(before, shutdown_delay_ms=1500))
    client.expect(202, "POST", "/api/v1/tools", raw=probe_bundle(real_hub.probe, "0.3.0"), headers=octet)
    assert detail(client)["upgrading"] is True
    client.expect(409, "POST", "/api/v1/tools", raw=probe_bundle(real_hub.probe, "0.4.0"), headers=octet)
    client.expect(409, "POST", "/api/v1/tools/spec-probe/rollback")
    client.expect(409, "DELETE", "/api/v1/tools/spec-probe")
    client.expect(409, "POST", "/api/v1/tools/spec-probe/restart")
    wait_version(client, "0.3.0", "bundle")
    client.expect(200, "PUT", "/api/v1/tools/spec-probe/config", body=before)
    client.expect(202, "DELETE", "/api/v1/tools/spec-probe")
    wait_version(client, "0.1.0", "folder")


def test_everything_the_hub_sent_the_probe_is_in_the_spec(real_hub: RealHub, spec: Spec) -> None:
    record = read_record(real_hub.probe_data)
    kinds = {m["type"] for m in record}
    assert {"registered", "configure", "action.call"} <= kinds, kinds
    for message in record:
        assert not spec.component_errors("WsServerMessage", message), message


def test_dashboard_events_are_in_the_spec(events: Events) -> None:
    wait_for(lambda: any(m.get("event") == "tool.state" for m in events.messages), what="a tool.state event")
    seen = {m.get("event") for m in events.messages}
    assert {"tool.state", "tool.log", "tool.removed", "config.changed", "field.changed"} <= seen, seen
    assert not events.problems, "\n".join(events.problems)


def test_every_documented_status_was_seen(spec: Spec, coverage: Coverage) -> None:
    """Run last (pytest keeps file order): the spec's operations and statuses
    that no test above produced."""
    missing = []
    for op in spec.operations:
        if op.operation_id == "openWebSocket":
            continue  # its 101 and 401 are covered over the WebSocket above
        documented = {s for s in op.responses if s != "default"}
        seen = coverage.seen.get(op.operation_id, set())
        for status in sorted(documented - seen - NOT_EXERCISED.get(op.operation_id, set())):
            missing.append(f"{op.operation_id} {status}")
    assert not missing, "never seen: " + ", ".join(missing)
