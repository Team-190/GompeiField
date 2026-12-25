#!/usr/bin/env bash
# Install smoke test for the .deb packages, on a clean Ubuntu 26.04 machine
# with systemd as PID 1 (a CI runner, a VM, or the systemd container that
# packaging/tests/smoke-deb-docker.sh starts). Needs root. It installs the
# packages, so don't run it on a machine you care about.
#
# Usage: packaging/tests/smoke-deb.sh <gompeifield-hub.deb> [<gompeifield-dashboard.deb>]
#
# Checks: the service starts and hello-field runs; the CLI works as root and
# as an ordinary user; set-password and a lifecycle change; the packaged
# Python hello-field bundle installs over the C++ one and is removed; killing the hub
# leaves no tool behind and systemd restarts it; a reinstall keeps the data and
# an edited config; the dashboard installs with every library it needs and
# starts; purge removes everything.
set -euo pipefail

hub_deb=${1:?usage: smoke-deb.sh <hub.deb> [<dashboard.deb>]}
dashboard_deb=${2:-}
[[ $(id -u) == 0 ]] || { echo "smoke-deb: run as root" >&2; exit 2; }
[[ -d /run/systemd/system ]] || { echo "smoke-deb: needs systemd as PID 1" >&2; exit 2; }
export DEBIAN_FRONTEND=noninteractive

step() { echo; echo "=== $*"; }
fail() {
  echo "FAIL: $*" >&2
  systemctl status gompeifieldd --no-pager -l 2>&1 | tail -20 >&2 || true
  journalctl -u gompeifieldd --no-pager -n 60 >&2 || true
  exit 1
}
# Retries a command for up to $1 seconds.
eventually() {
  local timeout=$1
  shift
  local end=$((SECONDS + timeout))
  until "$@" >/dev/null 2>&1; do
    ((SECONDS < end)) || return 1
    sleep 1
  done
}
tool_state() { gompeifield --json tool list | grep -A6 '"id": "hello-field"' | sed -n 's/.*"state": "\([^"]*\)".*/\1/p'; }
tool_running() { [[ $(tool_state) == running ]]; }
hello_pids() { pgrep -u gompeifield -x hello-field || true; }

step "install $(basename "$hub_deb")"
apt-get install -y -q "$(realpath "$hub_deb")"
dpkg -s gompeifield-hub | grep -E '^(Version|Depends|Recommends):'

step "the service is running"
eventually 30 systemctl is-active --quiet gompeifieldd || fail "gompeifieldd isn't active"
systemctl is-enabled --quiet gompeifieldd || fail "gompeifieldd isn't enabled"
[[ $(stat -c %U /var/lib/gompeifield) == gompeifield ]] || fail "data dir isn't owned by gompeifield"
[[ -d /var/lib/gompeifield/local-tools ]] || fail "no local-tools dir"

step "the CLI reaches the hub (root, local config and certificate)"
eventually 30 gompeifield status || fail "gompeifield status"
gompeifield status
eventually 30 tool_running || fail "hello-field isn't running (state: $(tool_state))"
gompeifield tool list

step "an ordinary user can read status too"
runuser -u nobody -- gompeifield status >/dev/null || fail "gompeifield status as nobody"
fp=$(gompeifieldd tls-fingerprint)
gompeifield --hub localhost --fingerprint "$fp" tool list >/dev/null || fail "--fingerprint"

step "set a password, then a change that needs it"
echo 'smoke-test-password' | gompeifieldd set-password
[[ $(stat -c %U /var/lib/gompeifield/auth.json) == gompeifield ]] || fail "auth.json isn't the hub's"
GOMPEIFIELD_PASSWORD=wrong-password gompeifield tool stop hello-field && fail "a wrong password worked"
GOMPEIFIELD_PASSWORD=smoke-test-password gompeifield tool restart hello-field || fail "restart"
GOMPEIFIELD_PASSWORD=smoke-test-password gompeifield tool stop hello-field || fail "stop"
[[ -z $(hello_pids) ]] || fail "hello-field still running after stop"
GOMPEIFIELD_PASSWORD=smoke-test-password gompeifield tool start hello-field || fail "start"

step "the Python runtime: the packaged hello-field bundle takes over, then goes"
bundle=$(ls /usr/lib/gompeifield/bundles/hello-field-*-python.gftool) || fail "no hello-field bundle"
/usr/bin/python3 -I -c 'import sys; sys.path.insert(0, "/usr/lib/gompeifield/python"); import ntcore, websockets, gompeifield' ||
  fail "the packaged Python runtime doesn't import"
out=$(GOMPEIFIELD_PASSWORD=smoke-test-password gompeifield tool install "$bundle" 2>&1) || fail "tool install: $out"
grep -q "hello-field: .* running (bundle)" <<<"$out" || fail "the bundle isn't running: $out"
pgrep -u gompeifield -f 'hello_field\.py' >/dev/null || fail "no Python hello-field process"
[[ -z $(hello_pids) ]] || fail "the C++ hello-field still runs beside the bundle"
[[ -d /var/lib/gompeifield/bundles/hello-field ]] || fail "the bundle isn't in the data dir"
out=$(GOMPEIFIELD_PASSWORD=smoke-test-password gompeifield tool remove hello-field 2>&1) || fail "tool remove: $out"
grep -q "hello-field: .* running (folder)" <<<"$out" || fail "the C++ hello-field didn't come back: $out"
[[ -n $(hello_pids) ]] || fail "no C++ hello-field process after the remove"

step "killing the hub takes its tools with it, and systemd restarts it"
old_hub=$(systemctl show -p MainPID --value gompeifieldd)
old_tool=$(hello_pids)
[[ -n $old_tool ]] || fail "hello-field has no process"
kill -KILL "$old_hub"
eventually 15 bash -c "! kill -0 $old_tool 2>/dev/null" || fail "hello-field ($old_tool) outlived the hub"
eventually 30 bash -c "[[ \$(systemctl show -p MainPID --value gompeifieldd) != 0 && \$(systemctl show -p MainPID --value gompeifieldd) != $old_hub ]]" ||
  fail "systemd didn't restart the hub"
eventually 30 tool_running || fail "hello-field didn't come back"
[[ $(hello_pids | wc -l) == 1 ]] || fail "expected one hello-field, found: $(hello_pids | tr '\n' ' ')"

step "reinstalling (as an upgrade does) keeps the data and config, and restarts the hub"
echo '# edited by the smoke test' >>/etc/gompeifield/gompeifieldd.toml
before=$(systemctl show -p MainPID --value gompeifieldd)
apt-get install -y -q --reinstall -o Dpkg::Options::=--force-confold "$(realpath "$hub_deb")" >/dev/null
grep -q 'edited by the smoke test' /etc/gompeifield/gompeifieldd.toml || fail "the edited config was replaced"
[[ -f /var/lib/gompeifield/auth.json ]] || fail "the password went away"
eventually 30 bash -c "[[ \$(systemctl show -p MainPID --value gompeifieldd) != $before ]]" || fail "the hub wasn't restarted"
eventually 30 tool_running || fail "hello-field after reinstall"

step "a clean stop stops the tools"
systemctl stop gompeifieldd
[[ -z $(hello_pids) ]] || fail "hello-field still running after systemctl stop"
systemctl start gompeifieldd
eventually 30 tool_running || fail "hello-field after start"

if [[ -n $dashboard_deb ]]; then
  step "install $(basename "$dashboard_deb")"
  apt-get install -y -q "$(realpath "$dashboard_deb")"
  [[ -x /usr/bin/gompeifield-dashboard ]] || fail "no gompeifield-dashboard"
  # Plugins link the Flutter engine library beside them without a search path
  # for it; the app has loaded it by then, so only libraries the bundle doesn't
  # ship count as missing.
  missing=$(ldd /usr/lib/gompeifield/dashboard/gompeifield_dashboard /usr/lib/gompeifield/dashboard/lib/*.so |
    grep 'not found' | while read -r lib _; do
      [[ -e /usr/lib/gompeifield/dashboard/lib/$lib ]] || echo "$lib"
    done || true)
  [[ -z $missing ]] || fail "the dashboard is missing libraries: $missing"
  [[ -f /usr/share/applications/org.team190.gompeifield_dashboard.desktop ]] || fail "no .desktop file"
  if command -v xvfb-run >/dev/null; then
    # It should start and keep running (exit 124 = still running at the timeout).
    set +e
    timeout 8 xvfb-run -a gompeifield-dashboard >/tmp/gf-dashboard.log 2>&1
    code=$?
    set -e
    [[ $code == 124 ]] || { cat /tmp/gf-dashboard.log >&2; fail "the dashboard exited with $code"; }
  else
    echo "(no xvfb-run: not starting the dashboard)"
  fi
fi

step "purge removes everything"
apt-get purge -y -q gompeifield-hub ${dashboard_deb:+gompeifield-dashboard}
for path in /usr/bin/gompeifieldd /usr/bin/gompeifield /usr/lib/gompeifield /etc/gompeifield \
  /var/lib/gompeifield /usr/lib/systemd/system/gompeifieldd.service /usr/bin/gompeifield-dashboard; do
  [[ ! -e $path ]] || fail "$path is still there"
done
[[ $(systemctl show -p LoadState --value gompeifieldd) == not-found ]] || fail "the unit is still loaded"
! pgrep -x gompeifieldd >/dev/null || fail "gompeifieldd is still running"
! pgrep -x hello-field >/dev/null || fail "hello-field is still running"

echo
echo "smoke-deb: all checks passed"
