"""FakeHub on its own, with a hand-written client in place of a Tool: it has to
notice everything the real hub would refuse. Mirrors
sdk/cpp/tests/fake_hub_test.cpp."""

from __future__ import annotations

import json
import threading
from collections.abc import Iterator
from pathlib import Path

import pytest
from websockets.sync.client import ClientConnection, connect

from gompeifield import ManifestInfo
from gompeifield.testing import ActionReply, FakeHub, wait_until

from .conftest import MANIFEST

REGISTER = {
    "type": "register",
    "tool_id": "sdk-test",
    "manifest_sha256": ManifestInfo.load(MANIFEST).sha256,
    "sdk_version": "1",
    "pid": 1,
}


@pytest.fixture
def hub() -> Iterator[FakeHub]:
    with FakeHub(MANIFEST) as fake:
        yield fake


def client_of(hub: FakeHub) -> ClientConnection:
    env = hub.environment()
    return connect(env.websocket_url, additional_headers={"Authorization": f"Bearer {env.token}"})


@pytest.fixture
def client(hub: FakeHub) -> Iterator[ClientConnection]:
    with client_of(hub) as ws:
        yield ws


def send(client: ClientConnection, **message: object) -> None:
    client.send(json.dumps(message))


def reports(hub: FakeHub, problem: str) -> bool:
    return wait_until(lambda: any(problem in seen for seen in hub.problems))


def test_wait_until_gives_up() -> None:
    assert not wait_until(lambda: False, timeout=0.001)


def test_reports_messages_that_arent_json_objects(hub: FakeHub, client: ClientConnection) -> None:
    send(client, **REGISTER)
    client.send(b"\x01\x02")
    client.send("not json")
    client.send("[]")
    assert reports(hub, "sent a binary message")
    assert reports(hub, "isn't JSON")
    assert reports(hub, "isn't an object")
    assert hub.connected  # none of them ends the connection


def test_reports_a_second_registration(hub: FakeHub, client: ClientConnection) -> None:
    send(client, **REGISTER)
    send(client, **REGISTER)
    assert reports(hub, "registered twice")


def test_reports_an_unsupported_sdk_version(hub: FakeHub, client: ClientConnection) -> None:
    send(client, **{**REGISTER, "sdk_version": "99"})
    assert reports(hub, "unsupported sdk_version")


def test_reports_missing_fields_and_closes_on_the_wrong_tool(hub: FakeHub, client: ClientConnection) -> None:
    send(client, type="register")
    for problem in ("string tool_id", "string manifest_sha256", "string sdk_version", "integer pid", "tool_id None"):
        assert reports(hub, problem)
    assert hub.wait_for_disconnect()


def test_closes_on_the_wrong_manifest(hub: FakeHub, client: ClientConnection) -> None:
    send(client, **{**REGISTER, "manifest_sha256": "0000"})
    assert reports(hub, "manifest_sha256 that doesn't match")
    assert hub.wait_for_disconnect()


def test_closes_when_something_comes_before_register(hub: FakeHub, client: ClientConnection) -> None:
    send(client, type="heartbeat", status="ok")
    assert reports(hub, "sent 'heartbeat' before register")
    assert hub.wait_for_disconnect()


def test_refuses_a_second_connection(hub: FakeHub, client: ClientConnection) -> None:
    assert wait_until(lambda: hub.connected)
    with client_of(hub):
        assert reports(hub, "a second control channel")
    assert hub.connected


def test_reports_bad_action_results(hub: FakeHub, client: ClientConnection) -> None:
    send(client, **REGISTER)
    assert hub.wait_for_registration()

    def answer(result: dict) -> None:
        for text in client:
            message = json.loads(text)
            if message["type"] == "action.call":
                send(client, type="action.result", call_id=message["call_id"], result=result)
                return

    def call(result: dict) -> ActionReply | None:
        # call_action() waits, so the answer comes from another thread.
        thread = threading.Thread(target=answer, args=(result,))
        thread.start()
        reply = hub.call_action("echo")
        thread.join()
        return reply

    reply = call({"message": "no ok"})
    assert reply is not None and not reply.ok
    assert reports(hub, "action.result without result.ok")

    assert call({"ok": True, "data": 5}) == ActionReply(True)
    assert reports(hub, "data that isn't an object")
    assert hub.connected


def test_a_client_that_vanishes_is_only_a_disconnect(hub: FakeHub, client: ClientConnection) -> None:
    send(client, **REGISTER)
    assert hub.wait_for_registration()
    with hub._cond:  # so the hub can't notice before it sends
        client.close(4000, "gone")
        hub.shutdown()
    assert hub.wait_for_disconnect()
    assert hub.problems == []


def test_takes_a_field_before_and_after_the_tool_is_there(hub: FakeHub, client: ClientConnection) -> None:
    hub.set_field({"version": 2})
    send(client, **REGISTER)
    assert json.loads(client.recv())["type"] == "registered"
    assert json.loads(client.recv())["field"] == {"version": 2}
    client.close()
    assert hub.wait_for_disconnect()
    hub.set_field({"version": 3})  # nobody to send it to
    assert hub.call_action("echo") is None


def test_has_no_answer_without_a_tool(hub: FakeHub) -> None:
    assert hub.call_action("echo") is None


def test_config_version_and_data_dir_are_yours(tmp_path: Path) -> None:
    manifest = tmp_path / "tool.toml"
    manifest.write_text('[tool]\nid = "bare"\n')
    with FakeHub(manifest, config={"rate": 1}, data_dir=tmp_path / "data") as given:
        assert given.environment().data_dir == tmp_path / "data"
        assert given.config_version == 1
        given.set_config({"rate": 2})
        assert given.config_version == 2
    (tmp_path / "data").mkdir()
    with FakeHub(manifest, data_dir=tmp_path / "data") as bare:  # no config.default.json: {}
        assert not bare.connected
    assert (tmp_path / "data").is_dir()  # yours, so it's kept
