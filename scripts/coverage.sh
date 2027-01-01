#!/usr/bin/env bash
# Runs every test and checks that they run every line and branch we ship: C++ (Clang),
# Python (coverage.py) and Dart (flutter test). To exclude a
# line that can't be tested, mark it and say why: "LCOV_EXCL_LINE: <why>" in C++,
# "pragma: no cover - <why>" in Python. Linux only.
#
#   scripts/setup-python.sh --coverage   # once
#   scripts/coverage.sh                  # more arguments go to cmake's configure
#
# Reports: build/linux-coverage/coverage/{cpp,python}/index.html, and
# dashboard/coverage/lcov.info.
set -euo pipefail
cd "$(dirname "$0")/.."

case "${1:-}" in
  -h|--help) sed -n '2,12p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
esac

build=build/linux-coverage
out=$build/coverage
python=${GF_PYTHON:-$PWD/.venv/bin/python}
if ! "$python" -c 'import coverage' 2>/dev/null; then
  echo "no coverage.py in $python: run scripts/setup-python.sh --coverage" >&2
  exit 1
fi
for tool in clang++ llvm-cov llvm-profdata; do
  command -v "$tool" >/dev/null || { echo "no $tool: install clang and llvm (scripts/setup-ubuntu.sh --coverage)" >&2; exit 1; }
done
jobs=$(( ($(nproc) + 1) / 2 ))

mkdir -p "$out/python"

# The dashboard doesn't need the C++ build, so it runs alongside.
(cd dashboard && flutter test --coverage --branch-coverage --timeout 60s) >"$out/dashboard.log" 2>&1 &
dashboard=$!
trap 'kill $dashboard 2>/dev/null || true' EXIT

cmake --preset linux-coverage -DGF_PYTHON="$python" "$@"
cmake --build --preset linux-coverage
# Counts from an earlier run would hide lines that stopped being tested.
rm -f "$build"/profiles/*.profraw
rm -f "$build"/python-coverage/data*
ctest --preset linux-coverage -j "$jobs"

if ! wait "$dashboard"; then
  cat "$out/dashboard.log" >&2
  echo "the dashboard's tests failed" >&2
  exit 1
fi
trap - EXIT

python3 scripts/llvm_report.py "$build" "$out"
cov() { "$python" -m coverage "$1" --rcfile=sdk/python/pyproject.toml --data-file="$build/python-coverage/data" "${@:2}"; }
cov combine -q
cov json -q -o "$out/python.json"
cov html -q -d "$out/python"

"$python" scripts/check_coverage.py --cpp "$out/cpp.json" --python "$out/python.json" \
  --dart dashboard/coverage/lcov.info
