#!/usr/bin/env python3
"""Turns a coverage build's counts into reports for check_coverage.py.

    llvm_report.py <build folder> <output folder>

Writes cpp.info (lines), cpp.json (branches) and cpp/index.html. Used by
scripts/coverage.sh and scripts/coverage.ps1.
"""

from __future__ import annotations

import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAGIC = (b"\x7fELF", b"MZ")


def programs(build: Path) -> list[str]:
    """Our own programs in the build: not dependencies, libraries or packed copies."""
    found = []
    for top in ("common", "hub", "sdk", "tests", "tools"):
        for path in sorted((build / top).rglob("*")):
            if path.is_file() and path.suffix in ("", ".exe") and "CMakeFiles" not in path.parts:
                with path.open("rb") as file:
                    if file.read(4).startswith(MAGIC):
                        found.append(str(path))
    return found


def main() -> int:
    build, out = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
    out.mkdir(parents=True, exist_ok=True)
    counts = [str(p) for p in (build / "profiles").glob("*.profraw")]
    merged = str(build / "all.profdata")
    subprocess.run(["llvm-profdata", "merge", "-sparse", *counts, "-o", merged], check=True)
    first, *rest = programs(build)
    what = [f"-instr-profile={merged}", first, *(arg for p in rest for arg in ("-object", p))]
    with (out / "cpp.info").open("wb") as file:
        subprocess.run(["llvm-cov", "export", "-format=lcov", *what], stdout=file, check=True)
    with (out / "cpp.json").open("wb") as file:
        subprocess.run(["llvm-cov", "export", "-skip-functions", *what], stdout=file, check=True)
    subprocess.run(
        ["llvm-cov", "show", "-format=html", f"-output-dir={out / 'cpp'}", "-show-branches=count"]
        + ["-show-instantiations=false", r"-ignore-filename-regex=(_deps|tests)[/\\]|[/\\](nix|usr)[/\\]", *what],
        check=True,
    )
    # llvm-cov's folders are closed to other users. CI runs this as root, and
    # later steps that search the whole checkout, as another user, would fail.
    for folder in (out / "cpp", *(out / "cpp").rglob("*/")):
        folder.chmod(0o755)
    return 0


if __name__ == "__main__":
    sys.exit(main())
