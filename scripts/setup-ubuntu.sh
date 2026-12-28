#!/usr/bin/env bash
# Installs the GompeiField build and lint toolchain on Ubuntu 26.04, at the
# versions pinned in versions.json. Used by CI and by developers who aren't
# on NixOS. Needs root (run with sudo, or as root in a container).
#
# Usage: scripts/setup-ubuntu.sh [--lint] [--dashboard] [--package] [--coverage]
#   --lint       also install the lint tools (clang-format, gersemi, validators, actionlint)
#   --dashboard  also install what the Flutter dashboard needs to build and
#                test on Linux (GTK, clang, Xvfb). Flutter itself comes from
#                https://docs.flutter.dev/install (CI: subosito/flutter-action),
#                at versions.json toolchain.flutter.
#   --package    also install what `cpack -G DEB` needs (dpkg-shlibdeps, file)
#   --coverage   also install Clang and LLVM, for scripts/coverage.sh
set -euo pipefail
cd "$(dirname "$0")/.."

LINT=0
DASHBOARD=0
PACKAGE=0
COVERAGE=0
for arg in "$@"; do
  case "$arg" in
    --lint) LINT=1 ;;
    --dashboard) DASHBOARD=1 ;;
    --package) PACKAGE=1 ;;
    --coverage) COVERAGE=1 ;;
    -h|--help) sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "unknown argument: $arg" >&2; exit 2 ;;
  esac
done

SUDO=""
if [[ $(id -u) -ne 0 ]]; then SUDO="sudo"; fi
export DEBIAN_FRONTEND=noninteractive

$SUDO apt-get update -q
$SUDO apt-get install -y -q --no-install-recommends \
  build-essential cmake ninja-build git ca-certificates curl python3 python3-venv jq \
  pkg-config libssl-dev

ver() { jq -r "$1" versions.json; }

# Check the minimums from versions.json.
version_ge() { [[ "$(printf '%s\n%s\n' "$2" "$1" | sort -V | head -1)" == "$2" ]]; }
check() {
  local name=$1 have=$2 want=$3
  if version_ge "$have" "$want"; then
    echo "ok: $name $have (>= $want)"
  else
    echo "error: $name $have is older than $want (versions.json)" >&2
    exit 1
  fi
}
check cmake "$(cmake --version | head -1 | awk '{print $3}')" "$(ver .toolchain.cmake_min)"
check gcc "$(gcc -dumpfullversion)" "$(ver .toolchain.gcc_min)"
check ninja "$(ninja --version)" "$(ver .toolchain.ninja_min)"
check openssl "$(pkg-config --modversion openssl)" "$(ver .toolchain.openssl_min)"

if [[ $DASHBOARD == 1 ]]; then
  # flutter build linux: clang, CMake, Ninja, GTK 3. Tests: Xvfb. Flutter's own
  # download needs unzip and xz.
  $SUDO apt-get install -y -q --no-install-recommends \
    clang libgtk-3-dev liblzma-dev unzip xz-utils xvfb xauth libgl1-mesa-dri
fi

if [[ $PACKAGE == 1 ]]; then
  $SUDO apt-get install -y -q --no-install-recommends dpkg-dev file
fi

if [[ $COVERAGE == 1 ]]; then
  $SUDO apt-get install -y -q --no-install-recommends clang llvm libclang-rt-dev
fi

if [[ $LINT == 1 ]]; then
  cf_major=$(ver .tools.clang_format_major)
  if $SUDO apt-get install -y -q --no-install-recommends "clang-format-$cf_major"; then
    $SUDO ln -sf "/usr/bin/clang-format-$cf_major" /usr/local/bin/clang-format
  else
    echo "warning: clang-format-$cf_major isn't packaged; using the default clang-format" >&2
    $SUDO apt-get install -y -q --no-install-recommends clang-format
  fi

  # Python validators, pinned to the versions.json series, and the CMake
  # formatter, at the exact version (formatting changes between releases), in
  # their own venv.
  python3 -m venv .venv-lint
  .venv-lint/bin/pip install -q \
    "check-jsonschema~=$(ver '.python_deps["check-jsonschema"]').0" \
    "openapi-spec-validator~=$(ver '.python_deps["openapi-spec-validator"]').0" \
    "gersemi==$(ver .tools.gersemi)"
  $SUDO ln -sf "$PWD/.venv-lint/bin/check-jsonschema" /usr/local/bin/check-jsonschema
  $SUDO ln -sf "$PWD/.venv-lint/bin/openapi-spec-validator" /usr/local/bin/openapi-spec-validator
  $SUDO ln -sf "$PWD/.venv-lint/bin/gersemi" /usr/local/bin/gersemi

  # actionlint: official release binary, at the pinned version.
  al=$(ver .tools.actionlint)
  curl -fsSL "https://github.com/rhysd/actionlint/releases/download/v${al}/actionlint_${al}_linux_amd64.tar.gz" \
    | $SUDO tar -xz -C /usr/local/bin actionlint
  actionlint --version | head -1
fi
