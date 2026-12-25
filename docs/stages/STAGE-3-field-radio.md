# Stage 3: Field Radio

> **Status:** not started. Needs Stage 0. Design: [tools/field-radio.md](../tools/field-radio.md).

## Goal

On a practice field, a laptop on the people SSID can run the Driver Station against a robot behind a VH-109 V2 while also browsing the internet. The whole network is set up from the GompeiField dashboard and tested in CI without hardware.

## Deliverables

- Hardware: the reference OpenWrt router chosen and documented, plus a parts list (router, V2, PoE wall adapter, cables)
- `tools/field-radio/`: config schema, config → UCI renderer, ubus JSON-RPC client (with an SSH/UCI fallback), apply with rollback, monitoring, backup and restore, dashboard panels (network map, clients)
- Profile A (one team). Profile B (several teams) if open question 1 allows it
- `testing/netns/`: the QEMU OpenWrt + network namespace harness, with the CI job
- A setup guide: router from factory to managed by GompeiField, and V2 settings applied with the official config utility

## Tasks

1. **Answer the open questions on real hardware first** ([field-radio.md, Open questions](../tools/field-radio.md#open-questions-stage-3)): robots per V2, DHCP on the robot segment, what the V2 expects upstream, V2 status access, and a source for the firmware lock. Update the design doc with the answers before writing the tool.
2. Pick and buy the reference router. Pin its OpenWrt version in `versions.json`.
3. Write the UCI renderer as pure functions (config in, UCI out), with golden-file unit tests.
4. Build the QEMU/netns harness and get it running in CI with a hand-written config.
5. Management client, safe apply with rollback, and the idempotence test.
6. Monitoring topics and dashboard panels.
7. Uplink modes: WAN Ethernet, then travelmate WiFi client.
8. Profile B (VLANs, isolation between teams), if Task 1 shows the hardware supports it.
9. HIL check with the real V2, the router and a robot.

## Tests that must exist

The Field Radio unit and [integration](../TESTING-AND-CI.md#field-radio-linux-runner) rows in Testing and CI, plus a contract test checking that the tool's published NT topics match its manifest.

## Exit criteria

- [ ] Every open question has a written answer with a source or a test result.
- [ ] CI shows, in the QEMU harness: a client reaches the robot and the internet at once, the uplink can't reach the robot, and re-applying the config changes nothing.
- [ ] On real hardware, a Driver Station laptop on the people SSID enables and drives a robot behind a V2 while streaming a video from the internet, for 30 minutes with no drops.
- [ ] Factory router → working field network in under 15 minutes, following only the setup guide.
