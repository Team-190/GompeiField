# Field Radio

> **Status:** the tool works for one team (Profile A) against a virtual OpenWrt router, WiFi excepted. It has never run on a real router or with a VH-109. See [What's built](#whats-built). Claims about the VH-109 V2 are marked **verified** (with a source) or **open**. Check the open ones on real hardware before relying on them.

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

**Verified** from WPILib's [Programming your Radio](https://frcdocs.wpilib.org/en/latest/docs/zero-to-robot/step-3/radio-programming.html) (read 2026-12-24):

- **Access Point mode** is chosen at the top of the radio's configuration page. Otherwise the AP is set up exactly like the robot radio. The two must use the same team number, suffix and 6 GHz WPA/SAE key, and they link on 6 GHz.
- The AP radio runs on wall power: the VH-117 PoE wall adapter, or 12 V wired to its Weidmuller terminals. Mount it high, with a clear line of sight to the robot.
- **Firmware can be updated**: you upload the "Radio Variant" image from the Vivid-Hosting firmware releases page on the radio's web page (`http://radio.local/`), with its SHA-256 checksum. Updating isn't needed on firmware 1.3.0 or later. The radio's fallback address is `http://192.168.69.1/`, reached from a laptop set to 192.168.69.2.
- The robot radio can also host a 2.4 GHz network for practice, and a V2 also a 5 GHz one. Vivid-Hosting doesn't recommend this, because of poor performance.

**Still unconfirmed, from team research:** the V2 runs **only Vivid-Hosting firmware** (no third-party images such as OpenWrt), and it **has no built-in internet uplink, NAT or routing**. The WPILib pages say nothing about either point. See [open question 5](#open-questions).

That's why the design uses the V2 **only as a stock FRC robot-link access point**, and puts everything else on a separate OpenWrt router.

### OpenWrt router

An OpenWrt router handles everything the V2 can't: the people SSID, VLANs, DHCP and DNS, routing, NAT, firewall and the uplink.

- **Reference device (confirm):** a WiFi 6, dual-band router supported by upstream OpenWrt (not just a vendor fork), with ≥ 4 gigabit LAN ports and a separate WAN port. One candidate is the GL.iNet GL-MT6000, which is supported in upstream OpenWrt. The final choice depends on hardware tests.
- **OpenWrt version:** pinned in `versions.json` and shared with the CI VM image.
- **Packages:** `rpcd`, `uhttpd-mod-ubus` (JSON-RPC management), `travelmate` (WiFi client uplink to venue WiFi or a hotspot), `umdns` (mDNS reflection between segments), `luci` (optional, for manual debugging).

## Topology

```
                 6 GHz (robot link, same as competition)
  robot radio ))))))))))))))))))  VH-109 V2 (AP mode, wall power, Vivid firmware)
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
- The router has a fixed address on the segment, outside every range FRC uses (proposed `10.TE.AM.254`; see [Addressing](#addressing-to-confirm)). It is the **default gateway and DNS** for people's devices.
- The router plays the part the **field network** plays at an event: it hands people addresses from the same pool the field uses, and it is their way out. The robot radio keeps its own small pool for robot devices, as it does on the field.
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

### Addressing (to confirm)

FRC's own plan, **verified** from WPILib's [IP Configurations](https://docs.wpilib.org/en/latest/docs/networking/networking-introduction/ip-configurations.html) (read 2026-12-24):

| Address | FRC use |
|---|---|
| `10.TE.AM.1` | Robot radio (static, set by the kiosk or when configuring the radio) |
| `10.TE.AM.2` | Robot controller (roboRIO / SystemCore), by DHCP from the robot radio |
| `10.TE.AM.3` | Reserved for the field network |
| `10.TE.AM.4` | The field's gateway and access point at an event; the **AP-mode radio** at home (static) |
| `10.TE.AM.5` | A Driver Station with a static address (subnet 255.0.0.0, so it reaches FMS without the gateway) |
| `10.TE.AM.6–19` | Other on-robot devices, static |
| `10.TE.AM.20–199` | The field's DHCP pool (Driver Stations), gateway `.4` |
| `10.TE.AM.200–219` | The robot radio's DHCP pool (robot devices) |

At home and in the pits there's no field, so the robot radio's DHCP also hands addresses to the Driver Station. WPILib gives no pool range for that case.

GompeiField's proposal fits in what's left over (`.220–.254` is unused by FRC):

| Address | GompeiField use |
|---|---|
| `10.TE.AM.254` | OpenWrt router on the team segment (gateway and DNS for people) |
| `10.TE.AM.250` | Hub (fixed, Profile A). In Profile B the hub uses its management VLAN address |
| `10.TE.AM.20–199` | DHCP pool for people (router), the same pool the field uses |

An earlier draft put the router at `.4` and the hub at `.5`. Both are taken: `.4` by the AP-mode radio, and `.5` by a static Driver Station.

Two DHCP servers can't both answer on the bridge. Whether the router's pool is safe depends on [open question 2](#open-questions).

## Open questions

1. **Robots per V2:** can one AP-mode V2 serve several robots (several team SSIDs or VLANs), or is it one per team? If it's one per team, Profile B needs one V2 per team, all on the router's switch, or a VH-113 for a full field.
2. **DHCP on the robot segment:** *partly answered.* The robot radio does run a DHCP server: `.200–.219` on the field, and at home it also serves the Driver Station (WPILib's IP Configurations). Still open:
   - Do its offers cross the 6 GHz link and the AP radio onto our bridge, where people's laptops would hear them?
   - Does the robot radio switch to the small `.200–.219` pool when something else (the field) is serving `.20–.199`, or only when the kiosk programs it for an event?
   - If its offers do reach the bridge, the router must either filter DHCP on its port to the V2, or hand out leases only on the people SSID.
3. **What the V2 expects upstream:** *partly answered.* At home the AP-mode radio takes the static address `10.TE.AM.4`. Still open: does it pass traffic from wired devices it doesn't know (the router, the hub, people on the bridge) across to the robot, and does it need anything from its Ethernet side (a gateway, DHCP)?
4. **V2 status:** does the V2 expose any read-only status (web page, SNMP, API) the tool can poll, beyond ping and link state?
5. **Firmware lock:** *partly answered.* The V2's firmware *can* be updated, with Vivid-Hosting's images through its web page (WPILib's Programming your Radio). Still open: confirm with a source that it accepts only Vivid-Hosting images, and that it has no uplink, NAT or routing. If either turns out wrong, re-check whether the router is still needed.

## What's built

`tools/fieldradio/` is a C++ tool on the C++ SDK. `core/` holds the logic (config, UCI model and diff, renderer, router client, controller); `app/` connects it to the hub.

### Set it up

1. On the router: a fresh OpenWrt, with a root password set.
2. Give the hub the address `10.TE.AM.250` by hand, next to the one it uses to reach the router now (`192.168.1.x`). The router moves to `10.TE.AM.254` when the config is applied, and undoes the change if the hub can't follow it there.
3. Put the passwords in `secrets.json` in the tool's data folder (`<hub data>/tools/fieldradio/data/`), readable only by the hub's user (`chmod 600`):

   ```json
   {"router": "the router's root password", "wifi": "the WiFi password"}
   ```

4. In the dashboard, set the team, and the router's port and radio names if they differ from the defaults. The tool then reports the certificate the router shows. If it's your router, copy that fingerprint into `router.certificate_sha256`. The tool sends no password before that.
5. Run `apply-network` with `preview` to list the changes, then without it to make them. `network/status` shows how it ends.

### How it behaves

- **It owns the router's `network`, `wireless`, `dhcp` and `firewall` settings.** Anything else in them is removed, except the loopback, global network settings, `odhcpd` and each radio's hardware settings. Radios the config doesn't name are turned off.
- **It backs up first.** Every apply and restore saves those four packages under `backups/` in the data folder. These files hold the WiFi password, so only their owner can read them.
- **It confirms only at the router's new address,** and no sooner than 4 s after applying, so a change that cuts the hub off is never kept.
- **DHCP isn't authoritative,** so the router doesn't refuse addresses the robot radio hands out ([open question 2](#open-questions)). It doesn't filter the radio's own offers.
- **Robot devices get no internet.** The firewall rejects `.1` to `.19`, except `.5` (a Driver Station), on the way to the uplink.
- **It works within LuCI's access rules** for the login it uses, so the router needs no extra packages.

### Differences from the design below

- **No hub secret store** exists yet, so passwords are in `secrets.json`.
- **Logs in as root** by default. `router.user` can name another user, but there's no ready-made limited one yet.
- **Backups are the four UCI packages,** not a full `sysupgrade` archive.
- **NT topics** are `robot/radio` and `robot/controller` instead of `robots/<team>/link`: a manifest lists fixed topics, and Profile A has one team.
- **Not built:** Profile B, WiFi and cellular uplinks, the SSH fallback, client counts per SSID (`clients/count` is DHCP leases), the client list, mDNS checks, and anything about the V2 beyond ping.

## Hub integration

The Field Radio tool runs under the hub like any other tool (see the [manifest table](../TOOL-SDK.md#how-the-first-party-tools-use-the-contract)). It talks to the router over the network, so it works the same on Windows and Ubuntu.

- **Declarative config:** the tool's config (teams, profile, SSIDs, uplink mode) is the single source of truth. The tool turns it into OpenWrt UCI (`network`, `wireless`, `dhcp`, `firewall`, `travelmate`), shows the diff, and applies it with `apply-network`.
- **Management API:** ubus JSON-RPC over HTTPS (`uhttpd-mod-ubus` + `rpcd`), using a dedicated router user with an rpcd ACL limited to what the tool needs. SSH + UCI is the fallback. Router credentials sit in the hub's secret store, and the tool config holds only a reference to them.
- **Safe apply:** OpenWrt's apply-with-rollback (`uci apply` with a timeout and confirm). If the tool can't reach the router after an apply, the router rolls back by itself.
- **Monitoring:** router up/down, uplink state and throughput, client count per SSID, and robot reachability (ping `10.TE.AM.1` and `.2`). All of it goes to NT4 under `/GompeiField/fieldradio/…` and to the dashboard network map.
- **V2:** the tool **can't configure** the V2. It monitors the V2 (ping, link state, anything from open question 4), and the dashboard links to the official FRC radio configuration utility with the settings the field needs.
- **Backup and restore:** `backup-router` saves a full `sysupgrade` backup plus the rendered UCI. `restore-router` puts back a known-good state.

## Security

- People SSIDs use WPA3-SAE (with WPA2 fallback only if needed), one passphrase per team, shown on the dashboard.
- The internet can't start connections inward (default deny on WAN, plus a check in CI; see [Testing and CI](../TESTING-AND-CI.md#field-radio-linux-runner)).
- The router's management interface listens only on the management VLAN or the hub's segment, never on people SSIDs in Profile B.

## Testing

See [Testing and CI](../TESTING-AND-CI.md). Unit tests check the UCI generated from the config against golden files, and the client against a mock router. `tests/fieldradio/openwrt_vm_test.py` boots OpenWrt in QEMU with network namespaces for the hub, robot, client and uplink. HIL runs use the real V2 and the reference router.
