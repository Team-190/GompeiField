from __future__ import annotations

import hashlib
import tomllib
from dataclasses import dataclass, field
from pathlib import Path

from ._errors import SdkError


def resolve_topic(tool_id: str, topic: str) -> str:
    """/GompeiField/<id>/<topic> for a relative topic; absolute ones unchanged."""
    return topic if topic.startswith("/") else f"/GompeiField/{tool_id}/{topic}"


@dataclass
class ManifestInfo:
    """The parts of gompeifield-tool.toml the SDK checks a tool against."""

    id: str
    sha256: str
    publishes: dict[str, str] = field(default_factory=dict)
    subscribes: dict[str, str] = field(default_factory=dict)
    actions: set[str] = field(default_factory=set)

    @classmethod
    def load(cls, path: str | Path) -> ManifestInfo:
        path = Path(path)
        try:
            raw = path.read_bytes()
        except OSError as e:
            raise SdkError(
                f"can't read the manifest {path} (the hub starts tools in their install directory)"
            ) from e
        try:
            doc = tomllib.loads(raw.decode("utf-8"))
        except (tomllib.TOMLDecodeError, UnicodeDecodeError) as e:
            raise SdkError(f"can't parse {path}: {e}") from e
        tool_id = doc.get("tool", {}).get("id", "")
        if not tool_id:
            raise SdkError(f"{path} has no tool.id")

        def topics(key: str) -> dict[str, str]:
            return {
                resolve_topic(tool_id, t["topic"]): t["type"]
                for t in doc.get("nt", {}).get(key, [])
                if isinstance(t, dict) and "topic" in t and "type" in t
            }

        return cls(
            id=tool_id,
            sha256=hashlib.sha256(raw).hexdigest(),
            publishes=topics("publishes"),
            subscribes=topics("subscribes"),
            actions={a["id"] for a in doc.get("actions", []) if isinstance(a, dict) and "id" in a},
        )
