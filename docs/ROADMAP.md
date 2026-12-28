# Roadmap

> **Status:** planning. A stage is done when its exit criteria are met **and** its tests run in CI. Each stage has its own doc with deliverables, tasks, tests and exit criteria.

| Stage | Name | Builds | Depends on | Doc |
|---|---|---|---|---|
| 0 | Hub, SDK and CI | `gompeifieldd`, control API, NT4 server, dashboard shell, C++/Python SDKs, `hellofield`, CI skeleton, packaging | none | [STAGE-0](stages/STAGE-0-hub-and-sdk.md) |
| 1 | Ground Truth (tags, half field) | Camera capture, calibration, tag pipeline, tracker, NT4 poses, raw and stitched streams, scene generator | Stage 0 | [STAGE-1](stages/STAGE-1-ground-truth-tags.md) |
| 2 | ML fallback and Live Video tab | Detection without tags, full field, `nt-stream/1` spec, the AdvantageScope tab and upstream PR | Stage 1 | [STAGE-2](stages/STAGE-2-ml-and-live-video.md) |
| 3 | Field Radio | V2 + OpenWrt network, the `fieldradio` tool, QEMU/netns integration tests | Stage 0 | [STAGE-3](stages/STAGE-3-field-radio.md) |
| 4 | Ecosystem | Tool bundles for third parties, docs for tool authors, more first-party tools | Stages 0–3 | [STAGE-4](stages/STAGE-4-ecosystem.md) |

Field Radio only depends on Stage 0, so it can run alongside the camera stages with separate people. It comes after them in the numbering because the team chose to do the camera work first.

## Decisions

Hub decisions D1–D5 were settled on 2026-12-24 (C++20 hub, HTTP/JSON + WebSocket API, TOML manifests, Flutter desktop dashboard (D4, revised the same day), field password for writes). See [decisions/](decisions/README.md).

## Proposed repo layout (built up across the stages)

```
GompeiField/
├── README.md
├── versions.json              # pinned toolchain/dependency versions (Stage 0)
├── api/openapi.yaml           # control API contract (Stage 0)
├── schemas/                   # manifest, field config, nt-stream specs (Stage 0, 3)
├── hub/                       # gompeifieldd (Stage 0)
├── dashboard/                 # Flutter desktop app (Stage 0)
├── sdk/cpp/  sdk/python/      # Tool SDKs + fake hub (Stage 0)
├── tools/
│   ├── hellofield/            # example and integration-test target (Stage 0)
│   ├── groundtruth/           # Stage 1–2, with its scene generator
│   └── fieldradio/            # Stage 3
├── testing/                   # misbehaving test tools, netns/QEMU harness, datasets (LFS)
├── packaging/                 # .deb, MSI
├── scripts/                   # setup-ubuntu.sh, setup-windows.ps1
├── .github/workflows/         # CI
└── docs/
```
