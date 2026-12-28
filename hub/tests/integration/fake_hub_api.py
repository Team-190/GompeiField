"""A stand-in for the hub's control API that answers in ways a real hub
shouldn't, for cli_errors_test.sh. Plain HTTP on a free port of 127.0.0.1,
which is written to the file given as the argument.

Tools: "ok" is stopped, "odd" has crashed and has no version, "broken" answers
with an error that isn't JSON, "picky" with a strange one, "going" and "going2"
are there for one more look after they're removed, "slowly" goes through every
state on the way to disabled, "again" takes a while to get a new pid, and any
other doesn't exist. Installing a bundle starts "odd".

Files in the working folder change that, while they exist: installs installs
"ok" instead, rolls-back "ok" 2.0.0, which is then rolled back;
session-is-a-list, small-bundles, good-field and no-cookie do what they say;
and the request in fails ("GET tools/ok") gets a 500.
"""

import json
import os
import sys
from http.server import BaseHTTPRequestHandler, HTTPServer

TOOLS = {
    "ok": {"id": "ok", "name": "Ok", "version": "1.0.0", "state": "stopped", "source": "bundle"},
    "odd": {"id": "odd", "name": "Odd", "version": None, "state": "crashed", "reason": "it fell over",
            "source": "bundle"},
}
for tool in TOOLS.values():
    tool.update(pid=None, last_rollback=None, upgrading=False, on_probation=False)


OLD = {"from": "0.9.0", "to": "0.8.0", "reason": "long ago"}
OTHER = {"from": "1.5.0", "to": "1.0.0", "reason": "someone asked"}
BACK = {"from": "2.0.0", "to": "1.0.0", "reason": "it crashed"}


def upon(name: str) -> bool:
    return os.path.exists(name)


class Hub(BaseHTTPRequestHandler):
    looks: dict[str, int] = {}  # how often each path has been asked for

    def answer(self, status: int, body: object = None, raw: bytes | None = None, cookie: bool = False) -> None:
        data = raw if raw is not None else b"" if body is None else json.dumps(body).encode()
        self.send_response(status)
        self.send_header("Content-Length", str(len(data)))
        if cookie:
            self.send_header("Set-Cookie", "session=yes; HttpOnly")
        self.end_headers()
        self.wfile.write(data)

    def handle_any(self) -> None:
        self.rfile.read(int(self.headers.get("Content-Length") or 0))
        path = self.path.removeprefix("/api/v1/")
        self.looks[path] = self.looks.get(path, 0) + 1
        look = self.looks[path]
        if upon("fails") and open("fails").read().strip() == f"{self.command} {path}":
            self.answer(500, {"title": "broken on purpose"})
        elif path == "session" and upon("session-is-a-list"):
            self.answer(200, [])
        elif path == "session":
            self.answer(200, {"password_set": True}) if self.command == "GET" else self.answer(204, cookie=not upon("no-cookie"))
        elif path == "hub":
            self.answer(200, {"version": "0.0.0", "nt4_port": 5810, "tls": {},
                              "max_bundle_bytes": 3 if upon("small-bundles") else 0})
        elif path == "field" and upon("good-field"):
            self.answer(200, {"version": 1})
        elif path == "field":
            self.answer(200, raw=b"{not json")
        elif path == "tools" and self.command == "POST" and upon("rolls-back"):
            self.answer(202, {"tool": TOOLS["ok"], "version": "2.0.0", "replaces": "1.0.0"})
            self.looks["tools/ok"] = 0
        elif path == "tools" and self.command == "POST" and upon("installs"):
            self.answer(202, {"tool": TOOLS["ok"], "version": "1.0.0", "replaces": None})
        elif path == "tools" and self.command == "POST":
            self.answer(202, {"tool": TOOLS["odd"], "version": None, "replaces": None})
        elif path == "tools":
            self.answer(200, list(TOOLS.values()))
        elif path.startswith("tools/broken"):
            self.answer(500, raw=b"plain words")
        elif path.startswith("tools/picky"):
            self.answer(422, {"detail": "no", "issues": "not a list"})
        elif path in ("tools/going", "tools/going2"):
            if self.command == "DELETE":
                self.answer(204)
            elif look == 2:
                self.answer(200, TOOLS["ok"])
            else:
                self.answer(404, {"title": "Not Found", "detail": "no tool"})
        elif path == "tools/slowly":
            states = ["starting", "registering", "stopping", "disabled"]
            self.answer(200, {"id": "slowly", "state": states[min(look, 4) - 1]})
        elif path == "tools/again":
            self.answer(200, {"id": "again", "state": "running", "pid": 1 if look < 3 else 2})
        elif path in ("tools/slowly/rollback", "tools/again/restart"):
            self.answer(202, {})
        elif path == "tools/ok" and upon("rolls-back"):
            last = [OLD, None, OTHER, BACK][min(look, 4) - 1]
            self.answer(200, {**TOOLS["ok"], "upgrading": look == 1, "last_rollback": last})
        elif path.startswith("tools/") and path.split("/")[1] in TOOLS:
            self.answer(200, TOOLS[path.split("/")[1]])
        elif path.startswith("tools/"):
            self.answer(404, {"title": "Not Found", "detail": "no tool"})
        else:
            self.answer(200, [])

    do_GET = do_POST = do_PUT = do_DELETE = handle_any

    def log_message(self, *args: object) -> None:
        pass


server = HTTPServer(("127.0.0.1", 0), Hub)
with open(sys.argv[1] + ".tmp", "w") as f:
    f.write(str(server.server_port))
os.replace(sys.argv[1] + ".tmp", sys.argv[1])
server.serve_forever()
