#!/usr/bin/env bash
# Runs the dashboard's integration tests (dashboard/integration_test/) against
# a real hub serving the C++ hello-field, on Linux. CI runs this under
# xvfb-run; on a desktop it opens a window for the run.
#
#   scripts/test-dashboard-e2e.sh <cmake build dir>    e.g. build/linux-debug
#
# The hub gets a fresh data dir and a field password, and listens on
# 127.0.0.1 on a free API port.
set -euo pipefail

if [[ $# -ne 1 ]]; then
  echo "usage: $0 <cmake build dir>" >&2
  exit 2
fi
# Headless unless asked otherwise (GF_E2E_WINDOW=1 shows the window).
if [[ -z "${GF_E2E_HEADLESS:-}" && -z "${GF_E2E_WINDOW:-}" ]] && command -v xvfb-run >/dev/null; then
  GF_E2E_HEADLESS=1 exec xvfb-run -a "$0" "$@"
fi
repo=$(cd "$(dirname "$0")/.." && pwd)
build=$(cd "$1" && pwd)
hub="$build/hub/gompeifieldd"
tool="$build/tools/cpp/hello-field"
[[ -x "$hub" ]] || { echo "no hub at $hub (build it first)" >&2; exit 1; }
[[ -x "$tool/bin/hello-field" ]] || { echo "no hello-field at $tool (build it first)" >&2; exit 1; }

work=$(mktemp -d)
hub_pid=""
cleanup() {
  if [[ -n "$hub_pid" ]] && kill -0 "$hub_pid" 2>/dev/null; then
    touch "$work/stop"
    for _ in $(seq 50); do kill -0 "$hub_pid" 2>/dev/null || break; sleep 0.1; done
    kill "$hub_pid" 2>/dev/null || true
  fi
  rm -rf "$work"
}
trap cleanup EXIT

mkdir -p "$work/tools"
cp -r "$tool" "$work/tools/hello-field"
password="dashboard-e2e-$RANDOM$RANDOM"
printf '%s\n' "$password" | "$hub" set-password --data-dir "$work/data" >/dev/null

nt_port=$((20000 + RANDOM % 20000))
"$hub" run --tools-dir "$work/tools" --data-dir "$work/data" --bind 127.0.0.1 \
  --http-port 0 --nt-port "$nt_port" --no-mdns \
  --ready-file "$work/ready.json" --stop-file "$work/stop" >"$work/hub.log" 2>&1 &
hub_pid=$!

for _ in $(seq 100); do
  [[ -s "$work/ready.json" ]] && break
  kill -0 "$hub_pid" 2>/dev/null || { cat "$work/hub.log" >&2; exit 1; }
  sleep 0.1
done
[[ -s "$work/ready.json" ]] || { echo "hub never became ready" >&2; cat "$work/hub.log" >&2; exit 1; }
ready=$(cat "$work/ready.json")
port=$(sed -E 's/.*"http_port":([0-9]+).*/\1/' <<<"$ready")
scheme=$(sed -E 's/.*"scheme":"([a-z]+)".*/\1/' <<<"$ready")
fingerprint=$(sed -E 's/.*"tls_fingerprint":"([0-9A-F:]*)".*/\1/' <<<"$ready")

cd "$repo/dashboard"
status=0
flutter test integration_test -d linux --reporter expanded \
  --dart-define=GF_HUB_URL="$scheme://127.0.0.1:$port" \
  --dart-define=GF_HUB_FINGERPRINT="$fingerprint" \
  --dart-define=GF_PASSWORD="$password" || status=$?
if [[ $status -ne 0 ]]; then
  echo "--- hub log ---" >&2
  tail -n 80 "$work/hub.log" >&2
fi
exit $status
