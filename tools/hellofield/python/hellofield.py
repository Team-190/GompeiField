"""hellofield (Python): the example GompeiField tool. It publishes a counter
and a fake robot driving a circle around the middle of the field, has one
action, and follows config changes live. Start new Python tools from this file.

The hub starts it with the GOMPEIFIELD_* environment, in the directory that
holds gompeifield-tool.toml. To try it without a hub, see
gompeifield.testing.FakeHub.
"""

from __future__ import annotations

import math
import sys
import time

from gompeifield import ActionResult, Tool
from gompeifield.geometry import Pose2d

FIELD_CENTER = (8.27, 4.035)  # meters, 2026 field
ANGULAR_SPEED = 0.5  # rad/s around the circle


def main() -> int:
    tool = Tool.from_env()

    # Touched only from SDK callbacks, which run one at a time: no locking.
    state = {"count": 0, "rate_hz": 10.0, "radius": 2.0, "field_version": -1}
    started = time.monotonic()

    counter = tool.nt.publish_int("counter")
    pose = tool.nt.publish_struct("pose", Pose2d)
    field_version = tool.nt.subscribe_int("/GompeiField/hub/field/version", -1)

    @tool.every(1 / state["rate_hz"])
    def tick() -> None:
        state["count"] += 1
        counter.set(state["count"])
        angle = ANGULAR_SPEED * (time.monotonic() - started)
        pose.set(
            Pose2d.of(
                FIELD_CENTER[0] + state["radius"] * math.cos(angle),
                FIELD_CENTER[1] + state["radius"] * math.sin(angle),
                angle + math.pi / 2,  # facing along the circle
            )
        )
        version = field_version.get()
        if version != state["field_version"]:
            state["field_version"] = version
            tool.log.info("field config version", version=version)

    @tool.on_configure
    def configure(config: dict, field_config: dict) -> None:
        state["rate_hz"] = float(config.get("publish_rate_hz", 10))
        state["radius"] = float(config.get("fake_pose_radius_m", 2))
        tick.set_period(1 / state["rate_hz"])
        tool.log.info("configured", publish_rate_hz=state["rate_hz"], fake_pose_radius_m=state["radius"])

    @tool.action("reset-counter")
    def reset_counter(params: dict) -> ActionResult:
        previous = state["count"]
        state["count"] = 0
        counter.set(0)
        return ActionResult.success("counter reset", {"previous": previous})

    @tool.on_shutdown
    def shutdown() -> None:
        tool.log.info("shutting down", count=state["count"])

    return tool.run()


if __name__ == "__main__":  # pragma: no branch - only ever run, not imported
    try:
        sys.exit(main())
    except Exception as e:  # noqa: BLE001 - report setup errors plainly, exit as a crash
        print(f"hellofield: {e}", file=sys.stderr)
        sys.exit(1)
