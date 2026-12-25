"""The checker itself: it must fail responses that break the spec, or a pass
from the other tests here means nothing."""

from __future__ import annotations

import json

from openapi import Spec

PROBLEM = "application/problem+json"
JSON = "application/json"


def problems(spec: Spec, method: str, path: str, status: int, content_type: str, body: object) -> list[str]:
    raw = body if isinstance(body, bytes) else json.dumps(body).encode()
    return spec.check_response(method, path, status, content_type, raw)[1]


def test_paths_match_their_operations(spec: Spec) -> None:
    assert spec.find("GET", "/api/v1/tools/hello-field/config/schema").operation_id == "getToolConfigSchema"
    assert spec.find("GET", "/api/v1/tools/hello-field/config").operation_id == "getToolConfig"
    assert spec.find("POST", "/api/v1/tools/hello-field/stop").operation_id == "toolLifecycle"
    assert spec.find("POST", "/api/v1/tools/hello-field/actions/reset").operation_id == "callToolAction"
    assert spec.find("GET", "/api/v1/tools/hello-field/logs?limit=5").operation_id == "getToolLogs"
    assert spec.find("POST", "/api/v1/recording/start").operation_id == "startRecording"
    assert spec.find("DELETE", "/api/v1/tools") is None


def test_passes_a_good_response(spec: Spec) -> None:
    good = {"id": "hello-field", "name": "Hello", "version": "1.0.0", "state": "running", "source": "folder"}
    assert problems(spec, "GET", "/api/v1/tools", 200, JSON, [good]) == []
    assert problems(spec, "POST", "/api/v1/session", 204, "", b"") == []
    detail = dict(good, manifest={}, pid=None)
    assert problems(spec, "GET", "/api/v1/tools/hello-field", 200, JSON + "; charset=utf-8", detail) == []


def test_fails_what_breaks_the_spec(spec: Spec) -> None:
    good = {"id": "hello-field", "name": "Hello", "version": "1.0.0", "state": "running", "source": "folder"}
    cases = {
        "missing field": ("GET", "/api/v1/tools", 200, JSON, [{"id": "hello-field"}], "required"),
        "bad enum": ("GET", "/api/v1/tools", 200, JSON, [dict(good, state="asleep")], "is not one of"),
        "bad slug": ("GET", "/api/v1/tools", 200, JSON, [dict(good, id="Hello Field")], "does not match"),
        "allOf part": ("GET", "/api/v1/tools/hello-field", 200, JSON, good, "'manifest' is a required"),
        "wrong type": ("GET", "/api/v1/hub", 200, PROBLEM, {"type": "x", "title": "x", "status": 500},
                       "isn't one the spec lists"),
        "undocumented status": ("GET", "/api/v1/hub", 302, "", b"", None),
        "body where none": ("DELETE", "/api/v1/session", 204, JSON, {}, "no body"),
        "not json": ("GET", "/api/v1/field", 200, JSON, b"{nope", "isn't JSON"),
        "unknown path": ("GET", "/api/v1/nope", 200, JSON, {}, "no such operation"),
        "problem without status": ("GET", "/api/v1/tools/x", 404, PROBLEM, {"type": "x", "title": "x"},
                                   "'status' is a required"),
        "validation without errors": ("PUT", "/api/v1/field", 422, PROBLEM,
                                      {"type": "x", "title": "x", "status": 422}, "'errors' is a required"),
    }
    for name, (method, path, status, content_type, body, expected) in cases.items():
        found = problems(spec, method, path, status, content_type, body)
        if expected is None:
            # getHub has `default`, so any status is documented; a 302 with no
            # body still fails, because `default` is a problem+json.
            assert found, name
            continue
        assert any(expected in p for p in found), f"{name}: {found}"


def test_messages(spec: Spec) -> None:
    assert spec.component_errors("WsServerMessage", {"type": "registered", "heartbeat_interval_ms": 200}) == []
    assert spec.component_errors("WsServerMessage", {"type": "registered", "heartbeat_interval_ms": 5})
    assert spec.component_errors("WsServerMessage", {"type": "configure", "config": {"version": 1}})
    assert spec.component_errors("WsClientMessage", {"type": "heartbeat", "status": "ok"}) == []
    assert spec.component_errors("WsClientMessage", {"type": "heartbeat", "status": "fine"})
    assert spec.component_errors("WsClientMessage", {"type": "dance"})


def test_requirements_follow_versions_json() -> None:
    from conftest import ROOT

    pins = json.loads((ROOT / "versions.json").read_text())["python_deps"]
    lines = (ROOT / "tests" / "conformance" / "requirements.txt").read_text().splitlines()
    wanted = {line.split("~=")[0]: line.split("~=")[1] for line in lines if "~=" in line and not line.startswith("#")}
    assert wanted == {"jsonschema": pins["jsonschema"], "pyyaml": pins["pyyaml"]}
