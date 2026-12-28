#!/usr/bin/env bash
# Makes .venv/ with the Python SDK (editable) and its test dependencies, at the
# pins in sdk/python/pyproject.toml (which follow versions.json; a test checks).
# CMake uses .venv/ for the Python SDK tests and the Python hellofield.
#
#   scripts/setup-python.sh            # uses python3
#   PYTHON=python3.13 scripts/setup-python.sh
#   scripts/setup-python.sh --coverage # also what scripts/coverage.sh needs
set -euo pipefail
cd "$(dirname "$0")/.."

COVERAGE=0
for arg in "$@"; do
  case "$arg" in
    --coverage) COVERAGE=1 ;;
    *) echo "unknown argument: $arg" >&2; exit 2 ;;
  esac
done

python=${PYTHON:-python3}
"$python" - <<'PY'
import json, sys
text = json.load(open("versions.json"))["toolchain"]["python"]
want = tuple(int(p) for p in text.split("."))
have = sys.version.split()[0]
if sys.version_info[:len(want)] < want:
    sys.exit(f"error: Python {have} is older than {text} (versions.json)")
print(f"ok: python {have} (>= {text})")
PY

"$python" -m venv .venv
.venv/bin/python -m pip install -q --upgrade pip
.venv/bin/python -m pip install -q -e "sdk/python[test]" -r tests/conformance/requirements.txt
if [[ $COVERAGE == 1 ]]; then
  pin() { .venv/bin/python -c 'import json, sys; print(json.load(open("versions.json"))["python_deps"][sys.argv[1]])' "$1"; }
  .venv/bin/python -m pip install -q "coverage~=$(pin coverage).0"
fi
.venv/bin/python -c "import ntcore, websockets, pytest; print('ok: pyntcore', ntcore.__version__, '| websockets', websockets.__version__, '| pytest', pytest.__version__)"
echo "Python SDK environment ready in .venv/ (reconfigure CMake to pick it up)"
