# D3: Tool manifests are TOML

**Status:** accepted, 2026-12-24

## Decision

Each tool has a `gompeifield-tool.toml` manifest. The hub turns it into JSON and validates it against [`schemas/manifest.schema.json`](../../schemas/manifest.schema.json) (JSON Schema 2020-12).

## Why

- Easy to write by hand and allows comments, which helps third-party authors.
- It maps cleanly onto JSON, so one JSON Schema checks it in the hub, in CI (`check-jsonschema` reads TOML directly) and in editors.

## Not chosen

- **JSON:** no extra parser needed, but no comments.
- **YAML:** comments, but implicit typing and indentation traps.

## Consequences

- The hub depends on a TOML parser (toml++) and a JSON Schema validator that supports 2020-12 (jsoncons).
- Tool config files and config schemas stay JSON, since they're machine-written and validated by JSON Schema directly.
