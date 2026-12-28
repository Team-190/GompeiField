#!/usr/bin/env bash
# ctest: what gompeifieldd and gompeifield say when they're used wrong, or
# when the hub misbehaves (a stand-in, fake_hub_api.py). Linux only.
#
# Usage: cli_errors_test.sh <gompeifieldd> <gompeifield> <python3>
set -euo pipefail
daemon=$1
cli=$2
python=$3
here=$(cd "$(dirname "$0")" && pwd)

work=$(mktemp -d)
fake_pid=""
cleanup() {
  [[ -n $fake_pid ]] && kill "$fake_pid" 2>/dev/null || true
  wait 2>/dev/null || true
  rm -rf "$work"
}
trap cleanup EXIT
cd "$work"  # so the default ./gompeifield-data is a fresh one
unset GOMPEIFIELD_PASSWORD NOTIFY_SOCKET

fail() { echo "FAIL: $*" >&2; exit 1; }
# expect <exit code> <pattern> <command...>
expect() {
  local want=$1 pattern=$2 out code=0
  shift 2
  out=$("$@" 2>&1 </dev/null) || code=$?
  [[ $code == "$want" ]] || fail "$*: exit $code, not $want: $out"
  grep -qE -- "$pattern" <<<"$out" || fail "$*: expected /$pattern/ in: $out"
}
echo "a file" >a-file
echo 'tls = 5' >bad.toml

# --- gompeifieldd
expect 2 "usage: gompeifieldd run" "$daemon"
expect 0 "usage: gompeifieldd run" "$daemon" --help
expect 2 "unknown command 'dance'" "$daemon" dance
expect 2 "usage:" "$daemon" --validate-manifest
expect 2 "unknown option '--dance'" "$daemon" run --dance
expect 2 "--bind needs a value" "$daemon" run --bind
expect 2 "--http-port needs a value" "$daemon" run --http-port
expect 0 "usage: gompeifieldd run" "$daemon" -h
expect 2 "--http-port must be a number from 0 to 65535" "$daemon" run --http-port 70000
expect 2 "--nt-port must be a number" "$daemon" run --nt-port 58x
expect 2 "tls: must be true or false" "$daemon" run --config bad.toml
expect 1 "can't create data dir" "$daemon" run --data-dir a-file/data
expect 2 "unknown option '--dance'" "$daemon" set-password --dance
expect 2 "tls: must be true or false" "$daemon" set-password --config bad.toml
expect 1 "at least 8 characters" "$daemon" set-password --data-dir data
expect 2 "unknown option '--iterations'" "$daemon" tls-fingerprint --iterations 5
expect 2 "--data-dir needs a value" "$daemon" tls-fingerprint --data-dir
expect 1 "no certificate at data/tls/cert.pem" "$daemon" tls-fingerprint --data-dir data
if [[ ! -e /etc/gompeifield/gompeifieldd.toml ]]; then  # else that hub's data dir is used
  expect 1 "no certificate at gompeifield-data/tls" "$daemon" tls-fingerprint
fi
set_password() { printf 'long enough\r\n' | "$daemon" set-password --iterations 1000 --data-dir "$1"; }
expect 0 "field password saved to data/auth.json" set_password data
expect 1 "can't create a-file/data" set_password a-file/data

# With every default but these, and told to stop at once.
touch stop
free=$("$python" -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1])')
expect 0 "tools \(none\)" "$daemon" run --bind 127.0.0.1 --http-port 0 --nt-port "$free" --no-mdns \
  --tools-dir nowhere --stop-file stop

mkdir defaults
cp -r "$here/../../../tools/hellofield" defaults/
touch stop  # the hub removes it
expect 0 "1 tool\(s\) installed" "$daemon" run --bind 127.0.0.1 --http-port 0 --nt-port "$free" --no-mdns \
  --tools-dir defaults --stop-file stop

# --- gompeifield, without a hub
expect 0 "usage: gompeifield " "$cli" -h
expect 0 "usage: gompeifield " "$cli" --help
expect 2 "usage: gompeifield " "$cli"
expect 0 "^gompeifield [0-9]+\." "$cli" version
expect 0 "^gompeifield [0-9]+\." "$cli" --version
expect 2 "unknown option '--dance'" "$cli" --dance
expect 2 "--hub needs a value" "$cli" --hub
expect 2 "tls: must be true or false" "$cli" --config bad.toml status
expect 1 "can't reach the hub at https://127.0.0.1:1 " "$cli" --cacert a-file --hub 127.0.0.1:1/ status
expect 1 "can't reach the hub at https://\[::1\]:5800 " "$cli" --cacert a-file --hub "[::1]" status
expect 1 "can't reach the hub at https://\[::1\]:1 " "$cli" --fingerprint "AA BB:CC" --hub "[::1]:1" status
# Where the hub is, and what to trust, from its config.
printf 'bind = "0.0.0.0"\nhttp_port = 1\ndata_dir = "nowhere"\n' >no-cert.toml
expect 1 "can't check this hub's certificate" "$cli" --config no-cert.toml status
printf 'bind = ""\nhttp_port = 1\ntls = false\n' >plain.toml
expect 1 "can't reach the hub at http://localhost:1 " "$cli" --config plain.toml status
printf 'http_port = 1\ntls_cert = "a-file"\n' >own-cert.toml
expect 1 "can't reach the hub at https://.*:1 " "$cli" --config own-cert.toml status
expect 1 "can't reach the hub at https://127.0.0.1:5800 |certificate" "$cli" --hub 127.0.0.1 status

# --- gompeifield, against a hub that answers oddly
"$python" "$here/fake_hub_api.py" port &
fake_pid=$!
for _ in $(seq 100); do [[ -s port ]] && break; sleep 0.1; done
[[ -s port ]] || fail "the stand-in hub didn't start"
f=("$cli" --hub "http://127.0.0.1:$(cat port)")
# The password chooses how the stand-in behaves (see fake_hub_api.py).
as() { local how=$1; shift; GOMPEIFIELD_PASSWORD=$how "$@"; }

expect 2 "usage: gompeifield " "${f[@]}" tool
expect 2 "usage: gompeifield " "${f[@]}" tool dance
expect 2 "usage: gompeifield " "${f[@]}" field
for usage in "tool list x" "tool install" "tool rollback" "tool start" "field dance" "field get x"; do
  # shellcheck disable=SC2086  # words
  expect 2 "usage: gompeifield " "${f[@]}" $usage
done
expect 2 "unknown command 'status'" "${f[@]}" status now
expect 0 "odd +crashed +- +Odd \(it fell over\)" "${f[@]}" tool list
expect 0 '"password_set": true' "${f[@]}" --json status
# TLS off, and a hub that leaves a value out.
plain=$("${f[@]}" status)
[[ $plain == *"TLS          off"*"password     set"*"field        version -"* ]] || fail "status: $plain"
expect 1 "the hub sent bad JSON for /api/v1/field" "${f[@]}" field get
expect 1 "can't read missing.json" "${f[@]}" field set missing.json
expect 1 "a-file isn't JSON" "${f[@]}" field set a-file
echo '[]' >list.json
expect 1 "must be a JSON object" "${f[@]}" field set list.json
expect 1 "500 plain words" as x "${f[@]}" tool stop broken
expect 1 "422 no" as x "${f[@]}" tool stop picky
expect 1 "404 no tool" as x "${f[@]}" tool restart nope
expect 0 '"state": "stopped"' as x "${f[@]}" --json tool stop ok
expect 0 '"state": "stopped"' as x "${f[@]}" --json tool rollback ok
expect 1 "odd - is crashed" as x "${f[@]}" tool install a-file
touch rolls-back
expect 1 "rolled ok back to 1.0.0: it crashed" as x "${f[@]}" tool install a-file
rm rolls-back
touch small-bundles
expect 1 "a-file is 7 bytes; this hub takes bundles up to 3" as x "${f[@]}" tool install a-file
rm small-bundles
expect 0 "going: removed" as x "${f[@]}" tool remove going
touch session-is-a-list
expect 1 "gompeifield: .*object" "${f[@]}" --json status
rm session-is-a-list

# States on the way to the one asked for.
expect 0 "slowly: - disabled" as x "${f[@]}" tool rollback slowly
expect 1 "odd: - crashed" as x "${f[@]}" tool rollback odd
expect 0 "again: running" as x "${f[@]}" tool restart again
touch installs
expect 0 "ok: 1.0.0 stopped" as x "${f[@]}" tool install a-file
rm installs

# The hub fails halfway: these requests do.
failing() { local which=$1; shift; echo "$which" >fails; expect 1 "500 broken on purpose" as x "${f[@]}" "$@"; rm fails; }
echo '{}' >object.json
failing "GET tools" status
failing "GET session" status
failing "POST session" tool install a-file
failing "GET hub" tool install a-file
failing "POST session" tool rollback ok
failing "GET tools/ok" tool rollback ok
failing "GET tools/ok" tool start ok
failing "GET field" field set object.json
touch good-field
failing "POST session" field set object.json
rm good-field

# A hub that sets no cookie.
touch no-cookie
expect 0 "going2: removed" as x "${f[@]}" tool remove going2
rm no-cookie
# --password-stdin beats the environment, and may be empty.
piped() { printf '%s' "$1" | GOMPEIFIELD_PASSWORD=x "${f[@]}" --password-stdin tool stop ok; }
expect 0 "ok: stopped" piped $'typed\n'
expect 0 "ok: stopped" piped ""

# The prompt, when there's no password in the environment.
prompted() { printf 'typed\r\n' | "${f[@]}" tool stop ok; }
expect 0 "field password: " prompted
[[ $("$python" "$here/in_a_terminal.py" secret-typed "${f[@]}" tool stop ok) == *"field password: "*"ok: stopped"* ]] ||
  fail "the prompt in a terminal"
if "$python" "$here/in_a_terminal.py" secret-typed "${f[@]}" tool stop ok | grep -q secret-typed; then
  fail "the terminal showed the password"
fi
echo "cli_errors_test: ok"
