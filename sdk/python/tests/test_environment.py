from pathlib import Path

import pytest

from gompeifield import Environment, LogLevel, ManifestInfo, SdkError, resolve_topic

from .conftest import MANIFEST

GOOD = {
    "GOMPEIFIELD_HUB_URL": "https://127.0.0.1:5800/",
    "GOMPEIFIELD_HUB_CA": "/data/tls/cert.pem",
    "GOMPEIFIELD_TOOL_ID": "hellofield",
    "GOMPEIFIELD_TOKEN": "tok",
    "GOMPEIFIELD_NT_SERVER": "127.0.0.1:5810",
    "GOMPEIFIELD_DATA_DIR": "/data/tools/hellofield/data",
    "GOMPEIFIELD_LOG_LEVEL": "warn",
}


def test_reads_everything() -> None:
    env = Environment.from_env(GOOD)
    assert env.hub_url == "https://127.0.0.1:5800"
    assert env.websocket_url == "wss://127.0.0.1:5800/api/v1/ws"
    assert env.hub_ca == Path("/data/tls/cert.pem")
    assert (env.tool_id, env.token) == ("hellofield", "tok")
    assert (env.nt_host, env.nt_port) == ("127.0.0.1", 5810)
    assert env.data_dir == Path("/data/tools/hellofield/data")
    assert env.log_level is LogLevel.WARN


def test_plain_http_and_ipv6() -> None:
    env = Environment.from_env(
        {**GOOD, "GOMPEIFIELD_HUB_URL": "http://[::1]:5800", "GOMPEIFIELD_NT_SERVER": "[::1]:5810",
         "GOMPEIFIELD_HUB_CA": "", "GOMPEIFIELD_LOG_LEVEL": ""}
    )
    assert env.websocket_url == "ws://[::1]:5800/api/v1/ws"
    assert env.nt_host == "::1"
    assert env.hub_ca is None
    assert env.log_level is LogLevel.INFO


@pytest.mark.parametrize(
    ("name", "value"),
    [("GOMPEIFIELD_TOKEN", ""), ("GOMPEIFIELD_NT_SERVER", "no-port"), ("GOMPEIFIELD_HUB_URL", "ftp://x")],
)
def test_names_what_is_wrong(name: str, value: str) -> None:
    with pytest.raises(SdkError, match=name):
        Environment.from_env({**GOOD, name: value})


def test_manifest() -> None:
    import hashlib

    info = ManifestInfo.load(MANIFEST)
    assert info.id == "sdk-test"
    assert info.sha256 == hashlib.sha256(MANIFEST.read_bytes()).hexdigest()
    assert info.publishes["/GompeiField/sdk-test/counter"] == "int"
    assert info.publishes["/GompeiField/sdk-test/poses"] == "struct:Pose3d[]"
    assert info.subscribes["/GompeiField/hub/field/version"] == "int"
    assert info.actions == {"echo", "boom", "unhandled"}
    with pytest.raises(SdkError):
        ManifestInfo.load("does-not-exist.toml")
    assert resolve_topic("t1", "a/b") == "/GompeiField/t1/a/b"
    assert resolve_topic("t1", "/Other/x") == "/Other/x"


def test_broken_manifests(tmp_path: Path) -> None:
    file = tmp_path / "gompeifield-tool.toml"
    file.write_text("[tool")
    with pytest.raises(SdkError, match="can't parse"):
        ManifestInfo.load(file)
    file.write_text('[tool]\nname = "No id"\n')
    with pytest.raises(SdkError, match="no tool.id"):
        ManifestInfo.load(file)
