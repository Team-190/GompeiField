#!/usr/bin/env bash
# Runs smoke-deb.sh in a throwaway Ubuntu 26.04 container with systemd as
# PID 1, so the .deb packages can be tested on a development machine without
# installing them there. The container is privileged (systemd needs cgroups)
# and removed afterwards.
#
# Usage: packaging/tests/smoke-deb-docker.sh <gompeifield-hub.deb> [<gompeifield-dashboard.deb>]
# Needs Docker (or Podman with GF_DOCKER=podman).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
hub=$(realpath "${1:?usage: smoke-deb-docker.sh <hub.deb> [<dashboard.deb>]}")
dashboard=${2:+$(realpath "$2")}
docker=${GF_DOCKER:-docker}
base=${GF_UBUNTU_IMAGE:-ubuntu:26.04}
image=gompeifield-smoke-systemd:${base#*:}

"$docker" build -q -t "$image" - >/dev/null <<EOF
FROM $base
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update -q && apt-get install -y -q --no-install-recommends systemd systemd-sysv dbus procps \
      ca-certificates xvfb xauth && \
    systemctl mask systemd-logind.service getty.target console-getty.service && \
    rm -rf /var/lib/apt/lists/*
STOPSIGNAL SIGRTMIN+3
CMD ["/sbin/init"]
EOF

name=gf-smoke-$$
cleanup() { "$docker" rm -f "$name" >/dev/null 2>&1 || true; }
trap cleanup EXIT

"$docker" run -d --name "$name" --privileged --cgroupns=private --tmpfs /run --tmpfs /run/lock \
  "$image" >/dev/null
# Wait for systemd to finish booting (degraded is fine in a container).
for _ in $(seq 60); do
  state=$("$docker" exec "$name" systemctl is-system-running 2>/dev/null || true)
  [[ $state == running || $state == degraded ]] && break
  sleep 1
done
"$docker" exec "$name" mkdir -p /smoke
"$docker" cp "$here/smoke-deb.sh" "$name:/smoke/"
"$docker" cp "$hub" "$name:/smoke/"
args=("/smoke/$(basename "$hub")")
if [[ -n $dashboard ]]; then
  "$docker" cp "$dashboard" "$name:/smoke/"
  args+=("/smoke/$(basename "$dashboard")")
fi
"$docker" exec "$name" bash -c 'apt-get update -q >/dev/null'
"$docker" exec "$name" bash /smoke/smoke-deb.sh "${args[@]}"
