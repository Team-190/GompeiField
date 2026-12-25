#!/usr/bin/env bash
# Builds the .deb packages in a clean Ubuntu 26.04 container, the same way CI
# does, and puts them in <out-dir>. The repo is mounted read-only; the build
# happens inside the container.
#
# Usage: scripts/package-linux.sh <out-dir> [--no-dashboard]
#   --no-dashboard  skip the dashboard package (no Flutter download)
# Needs Docker (or Podman with GF_DOCKER=podman).
set -euo pipefail
repo=$(cd "$(dirname "$0")/.." && pwd)
out=${1:?usage: scripts/package-linux.sh <out-dir> [--no-dashboard]}
dashboard=ON
[[ ${2:-} == --no-dashboard ]] && dashboard=OFF
mkdir -p "$out"
out=$(cd "$out" && pwd)
docker=${GF_DOCKER:-docker}
image=${GF_UBUNTU_IMAGE:-ubuntu:26.04}

"$docker" run --rm -v "$repo:/src:ro" -v "$out:/out" -e DASHBOARD="$dashboard" "$image" bash -euo pipefail -c '
  mkdir /work && cd /work
  # The source only: no host build trees or virtualenvs.
  tar -C /src --exclude=./build --exclude=./dashboard/build --exclude=./dashboard/.dart_tool \
    --exclude="./.venv*" -cf - . | tar -xf -
  scripts/setup-ubuntu.sh --package $( [[ $DASHBOARD == ON ]] && echo --dashboard )
  # The Python hello-field bundle and the Python tool runtime need it.
  scripts/setup-python.sh
  if [[ $DASHBOARD == ON ]]; then
    ver=$(jq -r .toolchain.flutter versions.json)
    curl -fsSL "https://storage.googleapis.com/flutter_infra_release/releases/stable/linux/flutter_linux_${ver}-stable.tar.xz" | tar -xJ -C /opt
    git config --global --add safe.directory "*"
    export PATH=/opt/flutter/bin:$PATH
    flutter --disable-analytics >/dev/null
  fi
  cmake --preset linux-package -DGOMPEIFIELD_PACKAGE_DASHBOARD=$DASHBOARD
  cmake --build --preset linux-package
  (cd build/linux-package && cpack -G DEB)
  cp build/linux-package/*.deb /out/
  chown "$(stat -c %u:%g /out)" /out/*.deb
'
ls -l "$out"/*.deb
