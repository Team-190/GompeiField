# Field Radio

> **Status:** design draft. Claims about the VH-109 V2 are marked **verified** (with a source) or **open**. Check the open ones on real hardware in [Stage 1](../stages/STAGE-1-field-radio.md) before relying on them.

Field Radio builds a field network where people's laptops and phones can reach **both the robot and the internet** at once. Drive team, programmers and visitors don't have to keep switching between the robot network and venue WiFi.

> **Scope:** labs, practice fields and offseason events. At official FRC events the field network is *FIRST*'s and private WiFi is restricted, so don't run Field Radio there.

## Hardware facts

### VH-109 Robot Radio V2

**Verified** from the [WCP product page](https://wcproducts.com/products/frc-radio-v2) (WCP-2212, read 2026-12-22):

- It can act as an access point ("The Robot Radio V2 (WCP-2212) can also act as an access point"). The VH-113 still works with V2 robot radios.
- It runs two radios at once: **2.4 GHz (AP or robot radio)** plus **one of 5 GHz or 6 GHz (AP or robot radio)**. **6 GHz AP mode needs wall power.**
- Every port is gigabit, and the input range is 4.5–60 VDC.
- PoE: it accepts passive PoE input. The ROBOT port also accepts 802.3at PoE in, and AUX1 and AUX2 supply 802.3at PoE out when the radio is powered from 12 VDC.
- Accessories: a PoE wall adapter (WCP-0561) and a PoE injector cable (WCP-2142).

**From team research, to confirm with a cited source:** the V2 runs **stock firmware only (it can't be reflashed)**, and it **has no built-in internet uplink, NAT or routing**.

That's why the design uses the V2 **only as a stock FRC robot-link access point**, and puts everything else on a separate OpenWrt router.

### OpenWrt router

An OpenWrt router handles everything the V2 can't: the people SSID, VLANs, DHCP and DNS, routing, NAT, firewall and the uplink.

- **Reference device (confirm):** a WiFi 6, dual-band router supported by upstream OpenWrt (not just a vendor fork), with ≥ 4 gigabit LAN ports and a separate WAN port. One candidate is the GL.iNet GL-MT6000, which is supported in upstream OpenWrt. The final choice depends on Stage 1 tests.
- **OpenWrt version:** pinned in `versions.json` and shared with the CI VM image.
- **Packages:** `rpcd`, `uhttpd-mod-ubus` (JSON-RPC management), `travelmate` (WiFi client uplink to venue WiFi or a hotspot), `umdns` (mDNS reflection between segments), `luci` (optional, for manual debugging).

## Topology

```
                 6 GHz (robot link, same as competition)
  robot radio ))))))))))))))))))  VH-109 V2 (AP mode, wall power, stock firmware)
  (V1/V1.5/V2)                       │ Ethernet
                                     ▼
                  ┌────────────── OpenWrt router ───────────────┐
   laptops ))))   │ SSID "GF-190"  ─┐                           │
   phones  ))))   │                 ├── br-team190 (VLAN 190)   │── LAN port ── VH-109 V2
                  │  hub (wired) ───┘    10.1.90.0/24           │
                  │                                             │
                  │  wan / travelmate ── NAT ── internet uplink │── WAN port ── venue Ethernet
                  └─────────────────────────────────────────────┘      (or venue WiFi / hotspot)
```

### Profile A: one team (the default)

- The team's robot segment `10.TE.AM.0/24` is a **bridge** on the router. It joins the V2's LAN port, the people SSID and the hub's port.
- People are **on the robot subnet**, so the Driver Station, NT4, mDNS (`roborio-TEAM-frc.local` or the SystemCore name) and SSH work exactly as they do on the robot network. Nothing is NATed between people and the robot.
- The router has a fixed address on the segment (proposed `10.TE.AM.4`, outside the usual robot device addresses) and is the **default gateway and DNS** for people's devices.
- Internet traffic goes from that bridge through NAT to the uplink. The robot keeps its own gateway (its radio), so it never routes to the internet.

Why bridge and not route? The Driver Station sends control packets to the robot on one UDP port, and the robot sends status back to the DS's address on a different port. That's two separate flows. NAT between the DS and the robot would break the return flow unless every DS laptop got its own port forward. Bridging avoids the problem.

### Profile B: several teams on one field

- One VLAN, bridge and SSID per team (`GF-190`, `GF-6328`, …). Each team's V2 (or the VH-113) connects to a router port set to that team's VLAN, or to a managed switch with trunked VLANs.
- Each team's bridge is set up like Profile A, with its own NAT to the shared uplink.
- Firewall: **segments can't reach each other** (teams can't drive each other's robots), and all of them reach the uplink. The hub sits on a separate management VLAN that's allowed into every segment, so Ground Truth and the dashboard reach everyone.

### Uplink modes

| Mode | How |
|---|---|
| WAN Ethernet | Router WAN port to venue Ethernet or a school network |
| WiFi client | `travelmate` joins venue WiFi or a phone hotspot on the router's 5 GHz radio. It shares airtime with the people SSID on that radio, so 2.4 GHz is preferred for people in this mode |
| Cellular | A USB modem or phone tethered to the router (optional, later) |
| None | The network still works for robot access; the dashboard shows "no uplink" |

### Addressing (to confirm in Stage 1)

| Address | Use |
|---|---|
| `10.TE.AM.1` | Robot radio (FRC convention) |
| `10.TE.AM.2` | Robot controller (roboRIO / SystemCore) |
| `10.TE.AM.4` | OpenWrt router on the team segment (gateway and DNS for people) |
| `10.TE.AM.5` | Hub (fixed, Profile A). In Profile B the hub uses its management VLAN address |
| `10.TE.AM.100–199` | DHCP pool for people (router) |

Don't hand out more addresses, or a different gateway, than the robot side expects; the DHCP open question below has to be answered first.

## Open questions (Stage 1)

1. **Robots per V2:** can one AP-mode V2 serve several robots (several team SSIDs or VLANs), or is it one per team? If it's one per team, Profile B needs one V2 per team, all on the router's switch, or a VH-113 for a full field.
2. **DHCP on the robot segment:** does the AP-mode V2, or the robot radio behind it, run a DHCP server on `10.TE.AM.0/24`? If so, the router's DHCP pool must not collide with it, or the router hands out leases only on the people SSID (DHCP snooping/filtering on the bridge port to the V2).
3. **What the V2 expects upstream:** which address and subnet does the AP-mode V2 want on its Ethernet, and does it pass traffic from devices it doesn't know on its wired side?
4. **V2 status:** does the V2 expose any read-only status (web page, SNMP, API) the tool can poll, beyond ping and link state?
5. **Firmware lock:** confirm, with a source, that V2 firmware can't be reflashed and has no uplink. If it turns out it can, re-check whether the router is still needed.

## Hub integration

The Field Radio tool runs under the hub like any other tool (see the [manifest table](../TOOL-SDK.md#how-the-first-party-tools-use-the-contract)). It talks to the router over the network, so it works the same on Windows and Ubuntu.

- **Declarative config:** the tool's config (teams, profile, SSIDs, uplink mode) is the single source of truth. The tool turns it into OpenWrt UCI (`network`, `wireless`, `dhcp`, `firewall`, `travelmate`), shows the diff, and applies it with `apply-network`.
- **Management API:** ubus JSON-RPC over HTTPS (`uhttpd-mod-ubus` + `rpcd`), using a dedicated router user with an rpcd ACL limited to what the tool needs. SSH + UCI is the fallback. Router credentials sit in the hub's secret store, and the tool config holds only a reference to them.
- **Safe apply:** OpenWrt's apply-with-rollback (`uci apply` with a timeout and confirm). If the tool can't reach the router after an apply, the router rolls back by itself.
- **Monitoring:** router up/down, uplink state and throughput, client count per SSID, and robot reachability (ping `10.TE.AM.1` and `.2`). All of it goes to NT4 under `/GompeiField/field-radio/…` and to the dashboard network map.
- **V2:** the tool **can't configure** the V2. It monitors the V2 (ping, link state, anything from open question 4), and the dashboard links to the official FRC radio configuration utility with the settings the field needs.
- **Backup and restore:** `backup-router` saves a full `sysupgrade` backup plus the rendered UCI. `restore-router` puts back a known-good state.

## Security

- People SSIDs use WPA3-SAE (with WPA2 fallback only if needed), one passphrase per team, shown on the dashboard.
- The internet can't start connections inward (default deny on WAN, plus a check in CI; see [Testing and CI](../TESTING-AND-CI.md#field-radio-linux-runner)).
- The router's management interface listens only on the management VLAN or the hub's segment, never on people SSIDs in Profile B.

## Testing

See [Testing and CI](../TESTING-AND-CI.md). Unit tests check the UCI generated from the config against golden files. Integration tests boot OpenWrt in QEMU with network namespaces for the robot, people and uplink. HIL runs use the real V2 and the reference router.
