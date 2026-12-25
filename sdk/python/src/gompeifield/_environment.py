from __future__ import annotations

import enum
import os
from dataclasses import dataclass
from pathlib import Path

from ._errors import SdkError


class LogLevel(enum.IntEnum):
    DEBUG = 0
    INFO = 1
    WARN = 2
    ERROR = 3

    @property
    def wire(self) -> str:
        return self.name.lower()


@dataclass
class Environment:
    """What the hub tells a tool through GOMPEIFIELD_* variables."""

    hub_url: str
    tool_id: str
    token: str
    nt_host: str
    nt_port: int
    data_dir: Path
    hub_ca: Path | None = None
    log_level: LogLevel = LogLevel.INFO

    @classmethod
    def from_env(cls, environ: dict[str, str] | None = None) -> Environment:
        env = os.environ if environ is None else environ

        def get(name: str, required: bool = True) -> str:
            value = env.get(name, "")
            if not value and required:
                raise SdkError(
                    f"{name} isn't set; tools are started by the hub (gompeifieldd), which sets it"
                )
            return value

        hub_url = get("GOMPEIFIELD_HUB_URL").rstrip("/")
        if not hub_url.startswith(("http://", "https://")):
            raise SdkError(f"GOMPEIFIELD_HUB_URL must start with http:// or https:// (got {hub_url!r})")
        nt = get("GOMPEIFIELD_NT_SERVER")
        host, _, port_text = nt.rpartition(":")
        if host.startswith("[") and host.endswith("]"):
            host = host[1:-1]
        try:
            port = int(port_text)
        except ValueError:
            port = 0
        if not host or not 0 < port < 65536:
            raise SdkError(f"GOMPEIFIELD_NT_SERVER must be host:port (got {nt!r})")
        ca = get("GOMPEIFIELD_HUB_CA", required=False)
        level = get("GOMPEIFIELD_LOG_LEVEL", required=False).upper()
        return cls(
            hub_url=hub_url,
            tool_id=get("GOMPEIFIELD_TOOL_ID"),
            token=get("GOMPEIFIELD_TOKEN"),
            nt_host=host,
            nt_port=port,
            data_dir=Path(get("GOMPEIFIELD_DATA_DIR")),
            hub_ca=Path(ca) if ca else None,
            log_level=LogLevel[level] if level in LogLevel.__members__ else LogLevel.INFO,
        )

    @property
    def websocket_url(self) -> str:
        if self.hub_url.startswith("https://"):
            return "wss://" + self.hub_url[len("https://") :] + "/api/v1/ws"
        return "ws://" + self.hub_url[len("http://") :] + "/api/v1/ws"
