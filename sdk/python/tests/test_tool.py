"""The Python SDK against its FakeHub: registration, config, actions, health,
logs, NT4, and every way run() can end. Mirrors sdk/cpp/tests/tool_test.cpp."""

from __future__ import annotations

import dataclasses
import time

import ntcore
import pytest

from gompeifield import (
    EXIT_CONFIG_ERROR,
    EXIT_FAILURE,
    EXIT_OK,
    ActionResult,
    ConfigError,
    Health,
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
