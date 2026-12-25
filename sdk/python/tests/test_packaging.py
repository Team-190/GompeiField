"""pyproject.toml's dependency pins must follow versions.json."""

import json
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]


def test_pins_follow_versions_json() -> None:
    versions = json.loads((ROOT / "versions.json").read_text())
    project = tomllib.loads((ROOT / "sdk/python/pyproject.toml").read_text())["project"]
    deps = project["dependencies"]
    assert f"pyntcore~={versions['wpilib']['version']}.0" in deps
    major = versions["python_deps"]["websockets"]
    assert any(d.startswith("websockets") and f"<{int(major) + 1}" in d for d in deps)
    assert project["requires-python"] == f">={versions['toolchain']['python']}"
