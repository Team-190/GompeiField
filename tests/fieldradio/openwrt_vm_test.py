#!/usr/bin/env python3
"""Field Radio against a real OpenWrt, on a virtual network.

Boots the OpenWrt image pinned in versions.json in QEMU, wires its four ports
to network namespaces, and lets the real hub and the built fieldradio tool set
it up. Then it checks the network from each side:

    hub    --- eth0 +---------+ eth1 --- uplink (fake internet, DHCP and DNS)
    robot  --- eth2 | OpenWrt |
    client --- eth3 +---------+

Linux only. Needs qemu-system-x86_64, iproute2 and unprivileged user
namespaces, but not root: everything runs in its own namespaces, so this
machine's network isn't touched. The router's WiFi isn't tested, as the virtual
one has none.

    tests/fieldradio/openwrt_vm_test.py --build build/linux-debug
"""

from __future__ import annotations

import argparse
import contextlib
import hashlib
import json
import os
import shutil
import socket
import ssl
import struct
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PASSWORD = "vm-test-password"
FACTORY = "192.168.1.1"
NET = "10.1.90."  # team 190
ROUTER = NET + "254"
HUB = NET + "250"
ROBOT = NET + "2"
# Not a documentation range (203.0.113.0/24): dnsmasq drops answers with those.
INTERNET = "198.18.0.1"
WAN = "198.18.0.50"  # what the fake internet's DHCP gives the router
PORTS = {"hub": 0, "uplink": 1, "robot": 2, "client": 3}  # name: eth<n>
PACKAGES = ("network", "dhcp", "firewall")


# --- Programs that run inside a namespace -------------------------------------


def dhcp_message(kind: int, op: int, xid: bytes, mac: bytes, yours: str, options: bytes) -> bytes:
    head = struct.pack("!BBBB4sHH4s4s4s4s", op, 1, 6, 0, xid, 0, 0x8000, bytes(4), socket.inet_aton(yours), bytes(4), bytes(4))
    return head + mac.ljust(16, b"\0") + bytes(192) + b"\x63\x82\x53\x63" + bytes((53, 1, kind)) + options + b"\xff"


def dhcp_options(message: bytes) -> dict[int, bytes]:
    out, at = {}, 240
    while at < len(message) and message[at] != 255:
        if message[at] == 0:
            at += 1
            continue
        size = message[at + 1]
        out[message[at]] = message[at + 2 : at + 2 + size]
        at += 2 + size
    return out


def broadcast_socket(port: int) -> socket.socket:
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE, b"eth0")
    sock.bind(("", port))
    return sock


def role_dhcp_server() -> None:
    """Gives every device WAN, with the fake internet as gateway and DNS."""
    sock = broadcast_socket(67)
    me = socket.inet_aton(INTERNET)
    options = bytes((54, 4)) + me + bytes((51, 4)) + struct.pack("!I", 3600) + bytes((1, 4, 255, 255, 255, 0))
    options += bytes((3, 4)) + me + bytes((6, 4)) + me
    while True:
        message, _ = sock.recvfrom(2048)
        kind = dhcp_options(message).get(53, b"\0")[0]
        if kind in (1, 3):  # discover, request
            reply = dhcp_message(2 if kind == 1 else 5, 2, message[4:8], message[28:34], WAN, options)
            sock.sendto(reply, ("255.255.255.255", 68))


def role_dhcp_client() -> None:
    """Prints the lease this device is offered and given, as JSON."""
    mac = bytes.fromhex(Path("/sys/class/net/eth0/address").read_text().strip().replace(":", ""))
    # Without an address yet, the kernel would drop the answer as misrouted.
    for name in ("all", "eth0"):
        Path(f"/proc/sys/net/ipv4/conf/{name}/rp_filter").write_text("0")
    sock = broadcast_socket(68)
    sock.settimeout(2)

    def ask(kind: int, options: bytes, want: int) -> bytes:
        for _ in range(8):
            xid = os.urandom(4)
            sock.sendto(dhcp_message(kind, 1, xid, mac, "0.0.0.0", options), ("255.255.255.255", 67))
            with contextlib.suppress(TimeoutError):
                while True:
                    reply = sock.recv(2048)
                    if reply[4:8] == xid and dhcp_options(reply)[53][0] == want:
                        return reply
        sys.exit("no DHCP answer")

    params = bytes((55, 3, 1, 3, 6))
    offer = ask(1, params, 2)
    ack = ask(3, params + bytes((50, 4)) + offer[16:20] + bytes((54, 4)) + dhcp_options(offer)[54], 5)
    given = dhcp_options(ack)
    print(json.dumps({"address": socket.inet_ntoa(ack[16:20]), "gateway": socket.inet_ntoa(given[3][:4]), "dns": socket.inet_ntoa(given[6][:4])}))


def role_dns_server() -> None:
    """Every name is the fake internet."""
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(("", 53))
    while True:
        query, sender = sock.recvfrom(2048)
        end = query.index(b"\0", 12) + 5
        is_a = query[end - 4 : end - 2] == b"\0\1"
        reply = query[:2] + b"\x81\x80\0\1" + (b"\0\1" if is_a else b"\0\0") + bytes(4) + query[12:end]
        if is_a:
            reply += b"\xc0\x0c\0\1\0\1" + struct.pack("!IH", 60, 4) + socket.inet_aton(INTERNET)
        sock.sendto(reply, sender)


def role_resolve(server: str, name: str) -> None:
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.settimeout(3)
    question = b"".join(bytes((len(part),)) + part.encode() for part in name.split(".")) + b"\0\0\1\0\1"
    sock.sendto(b"gf\1\0\0\1" + bytes(6) + question, (server, 53))
    reply = sock.recv(2048)
    print(socket.inet_ntoa(reply[-4:]) if reply[6:8] != b"\0\0" else "")


def role_tcp_server(port: str) -> None:
    """Tells everyone who connects the address they came from."""
    server = socket.create_server(("", int(port)))
    while True:
        connection, sender = server.accept()
        connection.sendall(sender[0].encode())
        connection.close()


def role_connect(*targets: str) -> None:
    """Holds a connection to every host:port at once; prints each answer, or "" for none."""
    sockets, answers = [], []
    for target in targets:
        host, port = target.split(":")
        try:
            sockets.append(socket.create_connection((host, int(port)), timeout=3))
        except OSError:
            sockets.append(None)
    for sock in sockets:
        try:
            answers.append(sock.recv(100).decode(errors="replace") if sock else "")
        except OSError:
            answers.append("connected")  # it waits for us to speak first
    print(json.dumps(answers))


# --- The test itself -----------------------------------------------------------


class Failed(Exception):
    pass


def check(what: str, ok: bool, detail: object = "") -> None:
    print(f"{'ok  ' if ok else 'FAIL'}  {what}" + (f"  ({detail})" if detail != "" and not ok else ""), flush=True)
    if not ok:
        raise Failed(what)


def run(*command: str) -> str:
    return subprocess.run(command, check=True, text=True, stdout=subprocess.PIPE).stdout


def inside(name: str, role: str, *args: str) -> list[str]:
    return ["ip", "netns", "exec", name, sys.executable, __file__, "--role", role, *args]


def ask(name: str, role: str, *args: str) -> str:
    return run(*inside(name, role, *args)).strip()


def connect(name: str, *targets: str) -> list[str]:
    return json.loads(ask(name, "connect", *targets))


def wait_for(what: str, condition, timeout: float):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if found := condition():
            return found
        time.sleep(0.5)
    check(what, False, f"not within {timeout:.0f} s")


def image(cache: Path) -> Path:
    pin = json.loads((ROOT / "versions.json").read_text())["openwrt"]
    file = cache / pin["url"].rsplit("/", 1)[1]
    if not file.exists():
        print(f"downloading {pin['url']}", flush=True)
        cache.mkdir(parents=True, exist_ok=True)
        with urllib.request.urlopen(pin["url"], timeout=60) as response:
            data = response.read()
        partial = file.with_suffix(".partial")
        partial.write_bytes(data)
        partial.rename(file)
    if hashlib.sha256(file.read_bytes()).hexdigest() != pin["sha256"]:
        sys.exit(f"{file} doesn't match its sha256 in versions.json; delete it to download it again")
    return file


def set_up_network() -> None:
    # On NixOS programs are found through /run, which is about to be hidden.
    found = [os.path.dirname(os.path.realpath(shutil.which(tool))) for tool in ("ip", "mount", "qemu-system-x86_64", "ssh") if shutil.which(tool)]
    os.environ["PATH"] = os.pathsep.join([*found, os.environ["PATH"]])
    run("mount", "-t", "tmpfs", "none", "/run")  # for ip netns; only this mount namespace sees it
    run("ip", "link", "set", "lo", "up")
    for name, n in PORTS.items():
        run("ip", "netns", "add", name)
        run("ip", "link", "add", f"br{n}", "type", "bridge")
        run("ip", "tuntap", "add", f"tap{n}", "mode", "tap")
        run("ip", "link", "add", f"veth{n}", "type", "veth", "peer", "name", "eth0", "netns", name)
        for port in (f"tap{n}", f"veth{n}"):
            run("ip", "link", "set", port, "master", f"br{n}", "up")
        run("ip", "link", "set", f"br{n}", "up")
        for device in ("lo", "eth0"):
            run("ip", "-n", name, "link", "set", device, "up")
    addresses = {"hub": ["192.168.1.2", HUB], "uplink": [INTERNET], "robot": [ROBOT, NET + "1"]}
    for name, own in addresses.items():
        for address in own:
            run("ip", "-n", name, "addr", "add", address + "/24", "dev", "eth0")
    # The worst case on both sides: a robot that uses the router as its way
    # out, and an attacker upstream who knows the robot network is behind it.
    run("ip", "-n", "robot", "route", "add", "default", "via", ROUTER)
    run("ip", "-n", "uplink", "route", "add", NET + "0/24", "via", WAN)


class Hub:
    """The real hub's control API, called from its own namespace's side."""

    def __init__(self) -> None:
        self.cookie = ""

    def request(self, method: str, path: str, body: object = None) -> object:
        # Through a namespace, so by a subprocess.
        out = run("ip", "netns", "exec", "hub", sys.executable, __file__, "--role", "http", method, path, self.cookie, json.dumps(body))
        reply = json.loads(out)
        if reply["cookie"]:
            self.cookie = reply["cookie"]
        if reply["status"] >= 400:
            raise Failed(f"{method} {path}: {reply}")
        return reply["body"]

    def tool(self) -> dict:
        return self.request("GET", "/api/v1/tools/fieldradio")

    def act(self, action: str, **params: object) -> dict:
        return self.request("POST", f"/api/v1/tools/fieldradio/actions/{action}", params)

    def log(self) -> list[str]:
        return [line["message"] for line in self.request("GET", "/api/v1/tools/fieldradio/logs?limit=1000")]


def role_http(method: str, path: str, cookie: str, body: str) -> None:
    request = urllib.request.Request("http://127.0.0.1:5800" + path, method=method)
    if cookie:
        request.add_header("Cookie", cookie)
    if method != "GET":
        request.add_header("Content-Type", "application/json")
        request.data = body.encode()
    try:
        response = urllib.request.urlopen(request, timeout=30)
    except urllib.error.HTTPError as error:
        response = error
    text = response.read().decode()
    print(json.dumps({"status": response.status, "cookie": (response.headers["Set-Cookie"] or "").split(";")[0], "body": json.loads(text) if text else None}))


def role_uci(address: str) -> None:
    """The router's settings, read without the tool. Anonymous sections by content, as their names change."""
    context = ssl.create_default_context()
    context.check_hostname = False
    context.verify_mode = ssl.CERT_NONE

    def call(session: str, name: str, method: str, args: dict) -> dict:
        body = {"jsonrpc": "2.0", "id": 1, "method": "call", "params": [session, name, method, args]}
        request = urllib.request.Request(f"https://{address}/ubus", json.dumps(body).encode(), {"Content-Type": "application/json"})
        return json.load(urllib.request.urlopen(request, context=context, timeout=5))["result"][1]

    session = call("0" * 32, "session", "login", {"username": "root", "password": ""})["ubus_rpc_session"]
    out = {}
    for package in PACKAGES:
        sections = call(session, "uci", "get", {"config": package})["values"].values()
        out[package] = sorted(
            json.dumps({k: v for k, v in s.items() if k != ".index" and not (k == ".name" and s[".anonymous"])}, sort_keys=True)
            for s in sections
        )
    print(json.dumps(out))


def test(build: Path, work: Path, start) -> None:
    for name, role, *args in (
        ("uplink", "dhcp-server"),
        ("uplink", "dns-server"),
        ("uplink", "tcp-server", "80"),
        ("robot", "tcp-server", "1740"),
        ("client", "tcp-server", "8080"),
    ):
        start(inside(name, role, *args), f"{name}-{role}")

    data = work / "data"
    subprocess.run([build / "hub/gompeifieldd", "set-password", "--data-dir", data], input=PASSWORD + "\n", text=True, check=True, stdout=subprocess.DEVNULL)
    tools = work / "tools"
    shutil.copytree(build / "tools/cpp/fieldradio", tools / "fieldradio")
    secrets = data / "tools/fieldradio/data/secrets.json"
    secrets.parent.mkdir(parents=True, exist_ok=True)
    secrets.touch(mode=0o600)
    secrets.write_text('{"router": ""}')  # OpenWrt has no password at first
    start(["ip", "netns", "exec", "hub", build / "hub/gompeifieldd", "run", "--tools-dir", tools, "--data-dir", data, "--bind", "0.0.0.0", "--no-tls", "--no-mdns"], "hub")

    hub = Hub()

    def answers() -> bool:
        with contextlib.suppress(subprocess.CalledProcessError):
            return bool(hub.request("GET", "/api/v1/hub"))
        return False

    wait_for("the hub starts", answers, 15)
    hub.request("POST", "/api/v1/session", {"password": PASSWORD})
    config = {
        "team": 190,
        "wifi": {"radios": []},
        "ports": {"team": ["eth0", "eth2", "eth3"], "uplink": "eth1"},
        "confirm_timeout_s": 10,
        "poll_interval_s": 1,
    }
    hub.request("PUT", "/api/v1/tools/fieldradio/config", config)

    # The tool shows the certificate it found and waits for us to trust it.
    def fingerprint() -> str:
        return next((line.split()[-1] for line in reversed(hub.log()) if "set router.certificate_sha256 to" in line), "")

    config["router"] = {"certificate_sha256": wait_for("the tool finds the router", fingerprint, 60)}
    check("the tool reports the router's certificate and doesn't log in", not any("connected" in line for line in hub.log()))
    hub.request("PUT", "/api/v1/tools/fieldradio/config", config)
    wait_for("the tool logs in", lambda: any(f"connected to the router at {FACTORY}" in line for line in hub.log()), 20)
    factory = ask("hub", "uci", FACTORY)

    def apply(action: str = "apply-network", **params: object) -> dict:
        reply = hub.act(action, **params)
        check(f"{action} starts", reply["ok"], reply["message"])
        return reply["data"]

    def ended(text: str):
        seen = len(hub.log())
        return lambda: any(text in line for line in hub.log()[seen:])

    # A hub that can't reach the new network: the router has to undo it.
    run("ip", "-n", "hub", "addr", "del", HUB + "/24", "dev", "eth0")
    done = ended("went back to the old ones")
    apply()
    wait_for("the tool notices it lost the router", done, 30)
    wait_for("the router is back at its old address", lambda: hub.act("backup-router")["ok"], 20)
    check("the router undid the change on its own", ask("hub", "uci", FACTORY) == factory)
    run("ip", "-n", "hub", "addr", "add", HUB + "/24", "dev", "eth0")

    done = ended("kept the new settings")
    original = apply()["backup"]
    wait_for("the router keeps the change", done, 30)
    wait_for("the uplink comes up", lambda: hub.act("test-uplink")["ok"], 20)

    lease = json.loads(ask("client", "dhcp-client"))
    host = int(lease["address"].rsplit(".", 1)[1])
    check("a client gets an address from the pool", lease["address"].startswith(NET) and 20 <= host <= 199, lease)
    check("its gateway and DNS are the router", lease["gateway"] == lease["dns"] == ROUTER, lease)
    run("ip", "-n", "client", "addr", "add", lease["address"] + "/24", "dev", "eth0")
    run("ip", "-n", "client", "route", "add", "default", "via", lease["gateway"])

    robot, internet = connect("client", f"{ROBOT}:1740", f"{INTERNET}:80")
    check("the client reaches the robot and the internet at once", robot != "" and internet != "", (robot, internet))
    check("the robot sees the client's own address (no NAT)", robot == lease["address"], robot)
    check("the internet sees only the router", internet == WAN, internet)
    check("the client reaches the hub at its fixed address", connect("client", f"{HUB}:5800") == ["connected"])
    check("DNS works for clients", ask("client", "resolve", ROUTER, "example.com") == INTERNET)
    check("the hub has a name", ask("client", "resolve", ROUTER, "gompeifield.gf.lan") == HUB)

    check("the robot answers on its own network", connect("client", f"{ROBOT}:1740") != [""])
    check("the robot can't reach the internet", connect("robot", f"{INTERNET}:80") == [""])
    outside = connect("uplink", f"{ROBOT}:1740", f"{lease['address']}:8080", f"{WAN}:443", f"{WAN}:80", f"{WAN}:22", f"{ROUTER}:443")
    check("the internet can't connect to the robot, the client or the router", not any(outside), outside)
    check("the robot network can connect to the last two", connect("robot", f"{lease['address']}:8080", f"{ROUTER}:443") == [ROBOT, "connected"])

    ours = ask("hub", "uci", ROUTER)
    check("applying again changes nothing", hub.act("apply-network")["message"] == "nothing to change")
    check("and leaves the settings alone", ask("hub", "uci", ROUTER) == ours)

    done = ended("kept the new settings")
    apply("restore-router", backup=original)
    wait_for("the router takes the backup", done, 30)
    check("restoring gives back the factory settings", ask("hub", "uci", FACTORY) == factory)


def main_in_namespace(build: Path, img: Path) -> int:
    running: list[subprocess.Popen] = []
    with tempfile.TemporaryDirectory(prefix="gf-openwrt-") as temp:
        work = Path(temp)

        def start(command: list, name: str) -> None:
            log = (work / f"{name}.log").open("wb")
            running.append(subprocess.Popen([str(c) for c in command], stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT))

        # OpenWrt adds its own data after the gzip stream, which gzip.open refuses.
        disk = work / "openwrt.img"
        disk.write_bytes(zlib.decompressobj(wbits=31).decompress(img.read_bytes()))
        set_up_network()
        nics = [
            part
            for n in PORTS.values()
            for part in ("-netdev", f"tap,id=n{n},ifname=tap{n},script=no,downscript=no", "-device", f"virtio-net-pci,netdev=n{n},mac=02:00:00:00:00:0{n}")
        ]
        accelerate = ["-enable-kvm"] if os.access("/dev/kvm", os.W_OK) else []
        started = time.monotonic()
        start(["qemu-system-x86_64", *accelerate, "-m", "256", "-display", "none", "-monitor", "none", "-serial", "stdio", "-drive", f"file={disk},format=raw,if=virtio", *nics], "openwrt")
        try:
            test(build, work, start)
            print(f"passed in {time.monotonic() - started:.0f} s")
            return 0
        except (Failed, subprocess.CalledProcessError) as error:
            print(f"failed: {error}")
            if shutil.which("ssh"):  # a fresh OpenWrt lets root in without a password
                look = "ip -4 addr; ps w | grep dns; cat /var/etc/dnsmasq.conf*; nft list ruleset; logread | grep -v kern | tail -n 60"
                for address in (ROUTER, FACTORY):
                    start(["ip", "netns", "exec", "hub", "ssh", "-F", "none", "-o", "ConnectTimeout=3", "-o", "StrictHostKeyChecking=no", "-o", "UserKnownHostsFile=/dev/null", f"root@{address}", look], f"router-{address}")
                for process in running[-2:]:
                    process.wait(20)
            for log in sorted(work.glob("*.log")):
                tail = log.read_text(errors="replace").splitlines()[-120:]
                print(f"--- {log.name}", *tail, sep="\n")
            return 1
        finally:
            for process in reversed(running):
                process.terminate()
            for process in running:
                try:
                    process.wait(15)
                except subprocess.TimeoutExpired:
                    process.kill()


def main() -> int:
    if sys.argv[1:2] == ["--role"]:
        globals()["role_" + sys.argv[2].replace("-", "_")](*sys.argv[3:])
        return 0
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build", type=Path, default=ROOT / "build/linux-debug")
    parser.add_argument("--in-namespace", type=Path, help=argparse.SUPPRESS)
    args = parser.parse_args()
    build = args.build.resolve()
    if args.in_namespace:
        return main_in_namespace(build, args.in_namespace)
    for tool in ("qemu-system-x86_64", "ip", "unshare"):
        if not shutil.which(tool):
            sys.exit(f"needs {tool}")
    img = image(build / "openwrt")
    # Own user, network, mount and process namespaces: when it ends, all of it goes.
    return subprocess.call(["unshare", "--user", "--map-root-user", "--net", "--mount", "--pid", "--fork", "--kill-child", "--mount-proc", sys.executable, __file__, "--build", build, "--in-namespace", img])


if __name__ == "__main__":
    sys.exit(main())
