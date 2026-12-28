#!/usr/bin/env bash
# ctest: gompeifieldd run --config (with systemd's notify protocol) driven by
# the gompeifield CLI. Linux only; the Windows service path is covered by the
# MSI smoke test.
#
# Usage: cli_test.sh <gompeifieldd> <gompeifield> <tools-dir> <python3>
set -euo pipefail
daemon=$1
cli=$2
tools=$3
python=$4

work=$(mktemp -d)
hub_pid=""
cleanup() {
  [[ -n $hub_pid ]] && kill "$hub_pid" 2>/dev/null || true
  wait 2>/dev/null || true
  rm -rf "$work"
}
trap cleanup EXIT
fail() {
  echo "FAIL: $*" >&2
  tail -30 "$work/hub.log" >&2 || true
  exit 1
}
expect() {  # expect <description> <pattern> <command...>
  local what=$1 pattern=$2
  shift 2
  local out
  out=$("$@" 2>&1) || true
  grep -qE "$pattern" <<<"$out" || fail "$what: expected /$pattern/ in: $out"
}

port() { "$python" -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1])'; }
http_port=$(port)
nt_port=$(port)
mkdir -p "$work/etc"
cat >"$work/etc/hub.toml" <<EOF
tools_dirs = ["$tools", "../local-tools"]
data_dir = "../data"
bind = "127.0.0.1"
http_port = $http_port
nt_port = $nt_port
mdns = false
EOF

# A stand-in for systemd's notify socket: records what the hub sends.
"$python" - "$work" >"$work/notify.log" 2>&1 <<'PY' &
import socket, sys
work = sys.argv[1]
sock = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
sock.bind(work + "/notify.sock")
sock.settimeout(170)  # the whole test: ctest allows 180 s
open(work + "/notify.ready", "w").close()
for _ in range(2):
    print(sock.recv(256).decode().replace("\n", " ").strip(), flush=True)
PY
for _ in $(seq 100); do [[ -e $work/notify.ready ]] && break; sleep 0.1; done

NOTIFY_SOCKET=$work/notify.sock "$daemon" run --config "$work/etc/hub.toml" \
  --backoff-initial-ms 200 --probation-ms 1000 >"$work/hub.log" 2>&1 &
hub_pid=$!
for _ in $(seq 100); do grep -q READY=1 "$work/notify.log" && break; sleep 0.1; done
grep -q "READY=1" "$work/notify.log" || fail "no READY=1 on the notify socket"
grep -q "MAINPID=$hub_pid" "$work/notify.log" || fail "READY without MAINPID=$hub_pid: $(cat "$work/notify.log")"
grep -q "no tools dir .*local-tools (skipped)" "$work/hub.log" || fail "a missing tools dir should be noted"

c=("$cli" --config "$work/etc/hub.toml")
running() { local out; out=$("${c[@]}" --json tool list) && grep -q '"state": "running"' <<<"$out"; }
for _ in $(seq 100); do running && break; sleep 0.2; done
running || fail "hellofield never ran"

expect "status" "gompeifieldd .*" "${c[@]}" status
expect "status shows no password yet" "password +not set" "${c[@]}" status
expect "tool list" "hellofield +running" "${c[@]}" tool list

fp=$("$daemon" tls-fingerprint --config "$work/etc/hub.toml")
expect "pinned by fingerprint" "hellofield" "$cli" --hub "127.0.0.1:$http_port" --fingerprint "$fp" tool list
expect "a wrong fingerprint is refused" "isn't the one trusted" \
  "$cli" --hub "127.0.0.1:$http_port" --fingerprint "AA:BB" tool list
touch "$work/stop"  # another hub, just to have its certificate
"$daemon" run --data-dir "$work/other" --bind 127.0.0.1 --http-port 0 --nt-port "$(port)" --no-mdns \
  --stop-file "$work/stop" >/dev/null 2>&1 || fail "the other hub"
expect "another hub's certificate" "isn't the one trusted" \
  "$cli" --hub "127.0.0.1:$http_port" --cacert "$work/other/tls/cert.pem" tool list
expect "no way to trust the hub" "can't check this hub's certificate" "$cli" --hub "127.0.0.1:$http_port" tool list

echo 'cli-test-password' | "$daemon" set-password --config "$work/etc/hub.toml" --iterations 1000 >/dev/null
expect "wrong password" "401 wrong password" env GOMPEIFIELD_PASSWORD=nope "${c[@]}" tool stop hellofield
export GOMPEIFIELD_PASSWORD=cli-test-password
expect "stop" "hellofield: stopped" "${c[@]}" tool stop hellofield
expect "start" "hellofield: running" "${c[@]}" tool start hellofield
expect "restart" "hellofield: running" "${c[@]}" tool restart hellofield
expect "disable" "hellofield: disabled" "${c[@]}" tool disable hellofield
expect "start while disabled" "409 tool is disabled" "${c[@]}" tool start hellofield
expect "enable" "hellofield: stopped" "${c[@]}" tool enable hellofield
expect "unknown tool" "404 no tool 'nope'" "${c[@]}" tool stop nope

"${c[@]}" field get >"$work/field.json"
expect "field set" "field config saved \(version 2\)" "${c[@]}" field set "$work/field.json"
expect "field set from stdin" "version 3" bash -c "\"\$0\" --config \"\$1\" field set - <\"\$2\"" "$cli" "$work/etc/hub.toml" "$work/field.json"
echo '{"version": 1, "season": "nope"}' >"$work/bad.json"
expect "an invalid field config" "422" "${c[@]}" field set "$work/bad.json"
unset GOMPEIFIELD_PASSWORD
expect "password from stdin" "version 4" bash -c "printf 'cli-test-password\n' | \"\$0\" --config \"\$1\" --password-stdin field set \"\$2\"" "$cli" "$work/etc/hub.toml" "$work/field.json"

export GOMPEIFIELD_PASSWORD=cli-test-password
# Bundles: pack a copy of hellofield at 0.2.0, install it over the tools-dir
# copy, roll back to that copy, install again and remove it.
expect "pack checks every listed platform" "entrypoint for windows-x86_64 isn't in the bundle" \
  "$cli" tool pack "$tools/hellofield" -o "$work/no.gftool"
cp -r "$tools/hellofield" "$work/hello-src"
sed -i 's/^version     = "0.1.0"/version     = "0.2.0"/' "$work/hello-src/gompeifield-tool.toml"
echo "stand-in" >"$work/hello-src/bin/hellofield.exe"
expect "pack" "hellofield-0.2.0.gftool" bash -c 'cd "$1" && "$0" tool pack hello-src' "$cli" "$work"
[[ -s $work/hellofield-0.2.0.gftool ]] || fail "pack wrote nothing"
expect "pack somewhere impossible" "hub.log" "$cli" tool pack "$work/hello-src" --output "$work/hub.log/x.gftool"
expect "install a non-bundle" "422" "${c[@]}" tool install "$work/hub.log"
expect "install a missing file" "can't read" "${c[@]}" tool install "$work/missing.gftool"
"${c[@]}" tool start hellofield >/dev/null 2>&1 || fail "start before the install"
# An upgrade keeps the tool running (or stopped) as it was.
expect "install" "hellofield: 0.2.0 running \(bundle\)" "${c[@]}" tool install "$work/hellofield-0.2.0.gftool"
expect "list shows the bundle" "hellofield +running" "${c[@]}" tool list
expect "rollback to the tools-dir copy" "hellofield: 0.1.0 running \(folder\)" "${c[@]}" tool rollback hellofield
expect "no bundle to roll back" "409" "${c[@]}" tool rollback hellofield
"${c[@]}" tool install "$work/hellofield-0.2.0.gftool" >/dev/null 2>&1 || fail "second install"
expect "remove" "hellofield: 0.1.0 running \(folder\)" "${c[@]}" tool remove hellofield
expect "remove a tools-dir tool" "409" "${c[@]}" tool remove hellofield
expect "usage" "usage: gompeifield" "$cli" frobnicate

kill -TERM "$hub_pid"
wait "$hub_pid" || fail "the hub exited with $?"
hub_pid=""
for _ in $(seq 50); do grep -q STOPPING=1 "$work/notify.log" && break; sleep 0.1; done
grep -q "STOPPING=1" "$work/notify.log" || fail "no STOPPING=1 on the notify socket"
echo "cli_test: ok"
