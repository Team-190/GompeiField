"""Runs a command in a terminal of its own, types a line, prints what it shows.

Usage: in_a_terminal.py <line> <command...>
"""

import os
import pty
import sys

typed = sys.argv[1].encode() + b"\n"
pid, terminal = pty.fork()
if pid == 0:
    os.environ.pop("GOMPEIFIELD_PASSWORD", None)
    os.execv(sys.argv[2], sys.argv[2:])

shown = b""
while True:
    try:
        data = os.read(terminal, 1024)
    except OSError:  # how Linux reports that the command has closed the terminal
        break
    if not data:
        break
    shown += data
    if typed and shown.endswith(b"password: "):
        os.write(terminal, typed)
        typed = b""
_, status = os.waitpid(pid, 0)
sys.stdout.write(shown.decode())
sys.exit(os.waitstatus_to_exitcode(status))
