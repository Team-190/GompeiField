"""Checks HTTP responses and WebSocket messages against api/openapi.yaml.

OpenAPI 3.1 schemas are JSON Schema 2020-12, so each one is validated with
jsonschema, with the spec's components in reach of its $refs. A response is
conformant when its status is listed for the operation (or there's a
`default`), its content type is one the spec lists, and its body matches that
content's schema. A response the spec gives no content must have no body.
"""

from __future__ import annotations

import json
import re
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

import yaml
from jsonschema import Draft202012Validator

Json = Any
METHODS = ("get", "put", "post", "delete", "patch")


@dataclass
class Operation:
    method: str
    template: str
    operation_id: str
    pattern: re.Pattern[str]
    responses: dict[str, Json]


@dataclass
class Coverage:
    """Which operations and statuses a test run exercised."""

    seen: dict[str, set[str]] = field(default_factory=dict)

    def add(self, operation_id: str, status: int) -> None:
        self.seen.setdefault(operation_id, set()).add(str(status))


class Spec:
    def __init__(self, path: Path) -> None:
        self.doc: Json = yaml.safe_load(path.read_text())
        self.components: Json = self.doc.get("components", {})
        self.operations: list[Operation] = []
        for template, item in self.doc["paths"].items():
            for method in METHODS:
                op = item.get(method)
                if op is None:
                    continue
                parts = re.split(r"\{[^/]+\}", template)
                regex = "^" + "[^/]+".join(re.escape(part) for part in parts) + "$"
                self.operations.append(
                    Operation(method.upper(), template, op["operationId"], re.compile(regex), op.get("responses", {}))
                )
        # Literal paths before templated ones, then the longest first.
        self.operations.sort(key=lambda o: (o.template.count("{"), -len(o.template)))
        self._validators: dict[str, Draft202012Validator] = {}

    # -- schemas -------------------------------------------------------------

    def _deref(self, node: Json) -> Json:
        while isinstance(node, dict) and "$ref" in node and len(node) == 1:
            ref = node["$ref"]
            assert ref.startswith("#/"), ref
            target: Json = self.doc
            for part in ref[2:].split("/"):
                target = target[part]
            node = target
        return node

    def validator(self, schema: Json) -> Draft202012Validator:
        key = json.dumps(schema, sort_keys=True)
        if key not in self._validators:
            root = dict(schema) if isinstance(schema, dict) else {"allOf": [schema]}
            root["components"] = self.components
            Draft202012Validator.check_schema(root)
            self._validators[key] = Draft202012Validator(root)
        return self._validators[key]

    def schema_errors(self, schema: Json, value: Json) -> list[str]:
        errors = sorted(self.validator(schema).iter_errors(value), key=lambda e: list(e.absolute_path))
        return [f"{'/' + '/'.join(map(str, e.absolute_path)) if e.absolute_path else '(root)'}: {e.message}" for e in errors]

    def component_errors(self, name: str, value: Json) -> list[str]:
        if name not in self.components.get("schemas", {}):
            raise KeyError(f"no schema components/schemas/{name} in the spec")
        return self.schema_errors({"$ref": f"#/components/schemas/{name}"}, value)

    # -- HTTP ------------------------------------------------------------------

    def find(self, method: str, path: str) -> Operation | None:
        path = path.split("?", 1)[0]
        for op in self.operations:
            if op.method == method.upper() and op.pattern.match(path):
                return op
        return None

    def check_response(
        self, method: str, path: str, status: int, content_type: str, body: bytes
    ) -> tuple[Operation | None, list[str]]:
        """Returns the operation and every way the response breaks the spec."""
        where = f"{method} {path} -> {status}"
        op = self.find(method, path)
        if op is None:
            return None, [f"{where}: no such operation in the spec"]
        response = op.responses.get(str(status)) or op.responses.get(f"{str(status)[0]}XX") or op.responses.get("default")
        if response is None:
            listed = ", ".join(op.responses)
            return op, [f"{where}: status {status} isn't documented for {op.operation_id} (spec: {listed})"]
        response = self._deref(response)
        content: Json = response.get("content") or {}
        media = content_type.split(";", 1)[0].strip().lower()
        if not content:
            if body.strip():
                return op, [f"{where}: the spec gives no body, but one came ({media}, {len(body)} bytes)"]
            return op, []
        if media not in content:
            return op, [f"{where}: content type {media or '(none)'} isn't one the spec lists ({', '.join(content)})"]
        schema = content[media].get("schema")
        if schema is None:
            return op, []
        try:
            value = json.loads(body) if body else None
        except json.JSONDecodeError as e:
            return op, [f"{where}: body isn't JSON: {e}"]
        return op, [f"{where}: {error}" for error in self.schema_errors(schema, value)]
