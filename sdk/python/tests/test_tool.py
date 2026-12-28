"""The Python SDK against its FakeHub: registration, config, actions, health,
logs, NT4, and every way run() can end. Mirrors sdk/cpp/tests/tool_test.cpp."""

from __future__ import annotations

import dataclasses
import threading
import time
from collections.abc import Callable, Iterator
from contextlib import contextmanager

import ntcore
import pytest
from websockets.sync.server import ServerConnection, serve

from gompeifield import (
    EXIT_CONFIG_ERROR,
    EXIT_FAILURE,
    EXIT_OK,
    ActionResult,
    ConfigError,
    Health,
    LogLevel,
    SdkError,
    Tool,
)
from gompeifield.geometry import Pose2d
from gompeifield.testing import FakeHub, wait_until

from .conftest import MANIFEST, Runner


def test_registers_configures_and_shuts_down(hub: FakeHub, tool: Tool) -> None:
    seen: list[int] = []
    shutdown_called: list[bool] = []

    @tool.on_configure
    def configure(config, field_config):
        assert field_config["version"] == 1
        seen.append(config["rate"])

    @tool.on_shutdown
    def on_shutdown():
        shutdown_called.append(True)

    runner = Runner(tool)
    assert hub.wait_for_registration()
    assert wait_until(lambda: seen == [5])  # config.default.json
    assert hub.wait_for_heartbeat("ok")
    hub.set_config({"rate": 9})
    assert wait_until(lambda: seen == [5, 9])
    hub.shutdown()
    assert runner.join() == EXIT_OK
    assert shutdown_called == [True]
    assert hub.wait_for_disconnect()


def test_answers_actions(hub: FakeHub, tool: Tool) -> None:
    @tool.action("echo")
    def echo(params):
        return ActionResult.success("echoed", params)

    @tool.action("boom")
    def boom(params):
        raise RuntimeError("kaboom")

    with pytest.raises(SdkError):
        tool.action("not-in-manifest", lambda p: None)

    runner = Runner(tool)
    assert hub.wait_for_registration()
    reply = hub.call_action("echo", {"n": 4})
    assert reply is not None and reply.ok and reply.message == "echoed" and reply.data == {"n": 4}
    reply = hub.call_action("boom")
    assert reply is not None and not reply.ok and reply.message == "kaboom"
    reply = hub.call_action("unhandled")
    assert reply is not None and not reply.ok
    hub.shutdown()
    assert runner.join() == EXIT_OK


def test_actions_may_return_dicts_or_none(hub: FakeHub, tool: Tool) -> None:
    results = iter([None, {"ok": False, "message": "nope"}])
    tool.action("echo", lambda params: next(results))
    runner = Runner(tool)
    assert hub.wait_for_registration()
    assert hub.call_action("echo").ok
    reply = hub.call_action("echo")
    assert reply is not None and not reply.ok and reply.message == "nope"
    hub.shutdown()
    assert runner.join() == EXIT_OK


def test_publishes_on_nt4_only_after_registering(hub: FakeHub, tool: Tool) -> None:
    counter = tool.nt.publish_int("counter")
    pose = tool.nt.publish_struct("pose", Pose2d)
    counter.set(7)
    pose.set(Pose2d.of(1, 2, 0.5))

    seen = hub.nt.getIntegerTopic("/GompeiField/sdk-test/counter").subscribe(-1)
    seen_pose = hub.nt.getStructTopic("/GompeiField/sdk-test/pose", Pose2d).subscribe(Pose2d())
    schemas = ntcore.MultiSubscriber(hub.nt, ["/.schema/"])
    time.sleep(0.3)
    assert seen.get() == -1, "published before registration"

    runner = Runner(tool)
    assert hub.wait_for_registration()
    assert wait_until(lambda: seen.get() == 7)
    assert wait_until(lambda: seen_pose.get().translation.y == 2)
    assert wait_until(lambda: hub.nt.getTopic("/.schema/struct:Pose2d").exists())
    hub.shutdown()
    assert runner.join() == EXIT_OK
    del schemas


def test_periodic_work_runs_from_first_configure_until_shutdown(hub: FakeHub, tool: Tool) -> None:
    state = {"configured": False, "early": False, "ticks": 0}

    @tool.on_configure
    def configure(config, field_config):
        time.sleep(0.1)
        state["configured"] = True

    @tool.every(0.02)
    def tick():
        if not state["configured"]:
            state["early"] = True
        state["ticks"] += 1

    runner = Runner(tool)
    assert wait_until(lambda: state["ticks"] >= 5)
    assert not state["early"]
    tick.set_period(3600)
    time.sleep(0.06)
    frozen = state["ticks"]
    time.sleep(0.1)
    assert state["ticks"] == frozen
    hub.shutdown()
    assert runner.join() == EXIT_OK


def test_health_and_logs_reach_the_hub(hub: FakeHub, tool: Tool) -> None:
    tool.log.info("before registering", k=1)

    @tool.on_configure
    def configure(config, field_config):
        tool.set_health(Health.DEGRADED, "camera 2 is dropping frames")

    runner = Runner(tool)
    assert hub.wait_for_log("before registering")
    assert hub.wait_for_heartbeat("degraded")
    assert any(b.reason == "camera 2 is dropping frames" for b in hub.heartbeats)
    first = hub.logs[0]
    assert (first.level, first.fields) == ("info", {"k": 1})
    tool.set_health(Health.OK, "ignored")
    assert hub.wait_for_heartbeat("ok")
    hub.shutdown()
    assert runner.join() == EXIT_OK


def test_config_error_exits_78(hub: FakeHub, tool: Tool) -> None:
    @tool.on_configure
    def configure(config, field_config):
        if config["rate"] > 6:
            raise ConfigError("rate too high for this camera")

    runner = Runner(tool)
    assert hub.wait_for_registration()
    hub.set_config({"rate": 60})
    assert runner.join() == EXIT_CONFIG_ERROR
    assert hub.wait_for_log("rate too high")


def test_request_stop_from_a_callback(hub: FakeHub, tool: Tool) -> None:
    @tool.action("echo")
    def echo(params):
        tool.request_stop(5)

    runner = Runner(tool)
    assert hub.wait_for_registration()
    hub.call_action("echo")
    assert runner.join() == 5


def test_raising_periodic_work_is_a_crash(hub: FakeHub, tool: Tool) -> None:
    @tool.every(0.01)
    def tick():
        raise RuntimeError("sensor unplugged")

    assert Runner(tool).join() == EXIT_FAILURE
    assert hub.wait_for_log("sensor unplugged")


def test_losing_the_hub_is_a_failure() -> None:
    fake = FakeHub(MANIFEST)
    tool = Tool(fake.environment(), manifest=MANIFEST)
    runner = Runner(tool)
    assert fake.wait_for_registration()
    fake.close()  # goes away without a shutdown
    assert runner.join() == EXIT_FAILURE


def test_wrong_token_or_no_hub(hub: FakeHub) -> None:
    env = dataclasses.replace(hub.environment(), token="wrong")
    assert Tool(env, manifest=MANIFEST, register_timeout=2).run() == EXIT_FAILURE
    env = dataclasses.replace(hub.environment(), hub_url="http://127.0.0.1:1")
    assert Tool(env, manifest=MANIFEST).run() == EXIT_FAILURE


def test_manifest_must_match_the_launch(hub: FakeHub) -> None:
    with pytest.raises(SdkError):
        Tool(dataclasses.replace(hub.environment(), tool_id="someone-else"), manifest=MANIFEST)
    with pytest.raises(SdkError):
        Tool(hub.environment(), manifest="missing.toml")


def test_raising_configure_is_a_crash(hub: FakeHub, tool: Tool) -> None:
    @tool.on_configure
    def configure(config, field_config):
        raise RuntimeError("no camera")

    assert Runner(tool).join() == EXIT_FAILURE
    assert hub.wait_for_log("configure failed: no camera")


def test_raising_shutdown_handler_is_logged(hub: FakeHub, tool: Tool) -> None:
    @tool.on_shutdown
    def on_shutdown():
        raise RuntimeError("stuck motor")

    runner = Runner(tool)
    assert hub.wait_for_registration()
    hub.shutdown()
    assert runner.join() == EXIT_OK
    assert hub.wait_for_log("shutdown handler failed: stuck motor")


def test_action_returning_nonsense_is_a_failure(hub: FakeHub, tool: Tool) -> None:
    tool.action("echo", lambda params: 5)
    runner = Runner(tool)
    assert hub.wait_for_registration()
    reply = hub.call_action("echo")
    assert reply is not None and not reply.ok and "returned int" in reply.message
    hub.shutdown()
    assert runner.join() == EXIT_OK


def test_every_log_level(hub: FakeHub, capsys: pytest.CaptureFixture[str]) -> None:
    env = dataclasses.replace(hub.environment(), log_level=LogLevel.INFO)
    tool = Tool(env, manifest=MANIFEST)
    tool.log.debug("too quiet")
    tool.log.warn("a warning")
    tool.log.error("an error")
    tool.log.log(LogLevel.INFO, "the last one", n=1)
    runner = Runner(tool)
    assert hub.wait_for_log("the last one")
    assert [line.level for line in hub.logs] == ["warn", "error", "info"]
    hub.shutdown()
    assert runner.join() == EXIT_OK
    tool.log.info("after the end")  # nobody to send it to
    assert "[info] after the end" in capsys.readouterr().err


def test_accessors_and_bad_calls(hub: FakeHub, tool: Tool) -> None:
    assert tool.environment.tool_id == "sdk-test"
    assert tool.data_dir == hub.environment().data_dir
    with pytest.raises(SdkError):
        tool.every(0, lambda: None)
    with pytest.raises(SdkError):
        tool.every(1, lambda: None).set_period(0)
    assert not tool.stopping
    runner = Runner(tool)
    assert hub.wait_for_registration()
    hub.shutdown()
    assert runner.join() == EXIT_OK
    assert tool.stopping
    with pytest.raises(SdkError, match="only be called once"):
        tool.run()
    assert not tool._send({"type": "heartbeat"})  # the channel is closed


@contextmanager
def scripted_hub(answer: Callable[[ServerConnection], None]) -> Iterator[str]:
    """A server that takes a tool's registration, then does what `answer` does."""

    def handle(ws: ServerConnection) -> None:
        ws.recv()
        answer(ws)
        for _ in ws:
            pass

    with serve(handle, "127.0.0.1", 0) as server:
        thread = threading.Thread(target=server.serve_forever)
        thread.start()
        try:
            yield f"http://127.0.0.1:{server.socket.getsockname()[1]}"
        finally:
            server.shutdown()
            thread.join()


def test_gives_up_when_the_hub_never_answers(hub: FakeHub, capsys: pytest.CaptureFixture[str]) -> None:
    with scripted_hub(lambda ws: None) as url:
        env = dataclasses.replace(hub.environment(), hub_url=url)
        tool = Tool(env, manifest=MANIFEST, register_timeout=0.05)
        tool.log.warn("never sent")
        assert tool.run() == EXIT_FAILURE
    shown = capsys.readouterr().err
    assert "didn't accept the registration in time" in shown
    assert "[warn] never sent" in shown


def test_ignores_what_it_cant_read(hub: FakeHub) -> None:
    def answer(ws: ServerConnection) -> None:
        for message in (b"\x01", "not json", "[]", '{"type": "registered"}', '{"type": "event"}',
                        '{"type": "shutdown"}'):
            ws.send(message)

    with scripted_hub(answer) as url:
        env = dataclasses.replace(hub.environment(), hub_url=url)
        assert Tool(env, manifest=MANIFEST).run() == EXIT_OK
