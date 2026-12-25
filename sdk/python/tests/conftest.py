from __future__ import annotations

import threading
from collections.abc import Iterator
from pathlib import Path

import pytest

from gompeifield import Tool
from gompeifield.testing import FakeHub

MANIFEST = Path(__file__).resolve().parents[2] / "fixtures" / "sdk-test" / "gompeifield-tool.toml"


class Runner:
    """Runs a tool on its own thread."""

    def __init__(self, tool: Tool) -> None:
        self.code: int | None = None
        self._thread = threading.Thread(target=self._run, args=(tool,), daemon=True)
        self._thread.start()

    def _run(self, tool: Tool) -> None:
        self.code = tool.run()

    def join(self, timeout: float = 10.0) -> int | None:
        self._thread.join(timeout)
        return self.code


@pytest.fixture
def hub() -> Iterator[FakeHub]:
    with FakeHub(MANIFEST) as fake:
        yield fake
        assert fake.problems == [], "contract problems seen by the fake hub"


@pytest.fixture
def tool(hub: FakeHub) -> Tool:
    return Tool(hub.environment(), manifest=MANIFEST)
