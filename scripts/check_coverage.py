#!/usr/bin/env python3
"""Fails unless the tests ran every line and branch we ship (docs/TESTING-AND-CI.md).

scripts/coverage.sh makes the reports and calls this, and scripts/coverage.ps1
does with --windows, which checks only the code Linux doesn't build. CI's lint
job runs it with --exclusions, which needs no reports: it only checks that
everything left out says why.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

# What we ship. Anything here that no report mentions counts as untested.
SHIPPED = {
    "common": ["common/src/**/*.cpp"],
    "hub": ["hub/src/**/*.cpp"],
    "sdk/cpp": ["sdk/cpp/src/**/*.cpp"],
    "sdk/python": ["sdk/python/src/**/*.py"],
    "tools/hellofield": ["tools/hellofield/cpp/**/*.cpp", "tools/hellofield/python/**/*.py"],
    "tools/groundtruth": ["tools/groundtruth/*/src/**/*.cpp"],
    "tools/fieldradio": ["tools/fieldradio/core/src/**/*.cpp", "tools/fieldradio/app/**/*.cpp"],
    "dashboard": ["dashboard/lib/**/*.dart"],
}

# Files only Windows builds. Linux skips these, and "#ifdef _WIN32" blocks.
WINDOWS_FILES = {"hub/src/platform/process_windows.cpp"}

# Percent, for what isn't at 100 yet. Only ever raise these.
LIMITS: dict[str, float] = {
    # Only reported so far: nobody has seen these numbers yet.
    "windows lines": 0.0,
    "windows branches": 0.0,
}

# A marker, then why: "// LCOV_EXCL_LINE: fork only fails when the machine is full"
MARKERS = {
    ".cpp": re.compile(r"LCOV_EXCL_(?:LINE|START|BR_LINE)(?P<why>.*)"),
    ".py": re.compile(r"pragma: no (?:cover|branch)(?P<why>.*)"),
    ".dart": re.compile(r"coverage:ignore-(?:line|start|file)(?P<why>.*)"),
}
MARKERS[".hpp"] = MARKERS[".cpp"]

# Lines of only braces and such.
NOT_CODE = re.compile(r"[\s{}();,]*")


@dataclass
class Counted:
    """What one file's report says: line -> ran, and branch -> taken."""

    lines: dict[int, bool] = field(default_factory=dict)
    branches: dict[tuple[int, int, str], bool] = field(default_factory=dict)  # line, column, outcome

    def line(self, number: int, ran: bool) -> None:
        self.lines[number] = self.lines.get(number, False) or ran

    def branch(self, number: int, column: int, outcome: str, taken: bool) -> None:
        key = (number, column, outcome)
        self.branches[key] = self.branches.get(key, False) or taken


Report = dict[str, Counted]


def left_out(source: list[str], prefix: str) -> set[int]:
    """The lines that LCOV_EXCL_ or coverage:ignore- markers leave out."""
    out: set[int] = set()
    inside = False
    for number, text in enumerate(source, 1):
        inside = inside or bool(re.search(prefix + "start", text, re.IGNORECASE))
        if inside:
            out.add(number)
        elif re.search(prefix + "line", text, re.IGNORECASE):
            out |= {number, number + text.strip().startswith("//")}  # alone on its line: the next one
        if re.search(prefix + "(stop|end)", text, re.IGNORECASE):
            inside = False
    return out


def windows_only(source: list[str]) -> set[int]:
    """The lines inside "#ifdef _WIN32", or the "#else" of "#ifndef _WIN32"."""
    out: set[int] = set()
    # For each open #if: whether its first part is Windows's, and its #else.
    stack: list[tuple[bool, bool]] = []
    for number, text in enumerate(source, 1):
        words = text.split("//")[0].split()
        if words and words[0].startswith("#if"):
            asks = words[1:] == ["_WIN32"]
            stack.append((asks and words[0] == "#ifdef", asks and words[0] == "#ifndef"))
        elif words[:1] == ["#else"]:
            stack.append((stack.pop()[1], False))
        elif words[:1] == ["#endif"]:
            stack.pop()
        elif any(now for now, _ in stack):
            out.add(number)
    return out


def cpp_report(path: Path, windows: bool) -> Report:
    """From scripts/llvm_report.py: lines from the .info, branches from the .json."""
    files: Report = {}
    sources: dict[str, list[str]] = {}

    def ours(filename: str) -> str | None:
        try:
            name = Path(filename).resolve().relative_to(ROOT).as_posix()
        except ValueError:
            return None
        if component_of(name) is None or "/tests/" in name:
            return None
        sources.setdefault(name, (ROOT / name).read_text(encoding="utf-8").splitlines())
        return name

    name: str | None = None
    for text in path.with_suffix(".info").read_text(encoding="utf-8").splitlines():
        if text.startswith("SF:"):
            name = ours(text[3:])
        elif text.startswith("DA:") and name:
            number, count = (int(n) for n in text[3:].split(",")[:2])
            if not NOT_CODE.fullmatch(sources[name][number - 1]):
                files.setdefault(name, Counted()).line(number, count > 0)

    for entry in json.loads(path.read_text(encoding="utf-8"))["data"][0]["files"]:
        name = ours(entry["filename"])
        for number, column, _, _, true, false, *_ in entry["branches"] if name else []:
            source = sources[name][number - 1]
            if re.search(r"\bswitch \($", source[: column - 1]) or source[column - 1 :].startswith("true)"):
                continue  # "none of the cases", which an enum's switch never takes, and "while (true)"
            files.setdefault(name, Counted()).branch(number, column, "true", true > 0)
            if not re.match(r"case\b|default\b", source[column - 1 :]):
                files[name].branch(number, column, "false", false > 0)

    for name, counted in files.items():
        source = sources[name]
        skip = left_out(source, "LCOV_EXCL_")
        only = set(range(1, len(source) + 1)) if name in WINDOWS_FILES else windows_only(source)
        skip |= (set(range(1, len(source) + 1)) - only) if windows else only
        no_branches = skip | {
            n + text.strip().startswith("//")  # on a line of its own, it's about the next one
            for n, text in enumerate(source, 1)
            if "LCOV_EXCL_BR_LINE" in text
        }
        # A decision right above left-out code can't go there either.
        no_branches |= {n - 1 for n in skip if n - 1 not in skip}
        counted.lines = {n: ran for n, ran in counted.lines.items() if n not in skip}
        counted.branches = {b: taken for b, taken in counted.branches.items() if b[0] not in no_branches}
    return files


def python_report(path: Path) -> Report:
    files: Report = {}
    for name, entry in json.loads(path.read_text(encoding="utf-8"))["files"].items():
        counted = files.setdefault(name, Counted())
        for key, ran in (("executed", True), ("missing", False)):
            for number in entry[f"{key}_lines"]:
                counted.line(number, ran)
            for start, end in entry[f"{key}_branches"]:
                counted.branch(start, 0, f"to line {end}" if end > 0 else "leaving", ran)
    return files


def dart_report(path: Path) -> Report:
    files: Report = {}
    counted, skip = Counted(), set[int]()
    for text in path.read_text(encoding="utf-8").splitlines():
        if text.startswith("SF:"):
            name = "dashboard/" + text[3:].replace("\\", "/")
            counted = files.setdefault(name, Counted())
            skip = left_out((ROOT / name).read_text(encoding="utf-8").splitlines(), "coverage:ignore-")
            skip |= {number - 1 for number in skip}  # the decision directly above left-out code
        elif text.startswith("DA:"):
            number, count = text[3:].split(",")[:2]
            counted.line(int(number), int(count) > 0)
        elif text.startswith("BRDA:"):
            number, _, branch, count = text[5:].split(",")
            if int(number) not in skip:
                counted.branch(int(number), int(branch), "taken", count not in ("-", "0"))
    return files


def ranges(numbers: list[int]) -> str:
    """[1, 2, 3, 7] -> "1-3, 7"."""
    out: list[list[int]] = []
    for n in sorted(numbers):
        if out and out[-1][1] == n - 1:
            out[-1][1] = n
        else:
            out.append([n, n])
    return ", ".join(str(a) if a == b else f"{a}-{b}" for a, b in out)


def component_of(name: str) -> str | None:
    return next((c for c in SHIPPED if name.startswith(c + "/")), None)


def countable(path: Path) -> bool:
    """Whether a file has lines to run: it isn't empty, or excluded as a whole."""
    text = path.read_text(encoding="utf-8")
    return bool(text.strip()) and "coverage:ignore-file" not in text


def check_all(files: Report) -> list[str]:
    failures = [f"{name}: in a report, but not part of any component in SHIPPED" for name in files if not component_of(name)]
    for component, patterns in SHIPPED.items():
        measured = {name: counted for name, counted in files.items() if component_of(name) == component}
        for path in (path for pattern in patterns for path in ROOT.glob(pattern)):
            name = path.relative_to(ROOT).as_posix()
            if name not in measured and name not in WINDOWS_FILES and countable(path):
                failures.append(f"{name}: no test loads this file")
        failures += check(component, measured)
    return failures


def check_windows(files: Report) -> list[str]:
    failures = [f"{name}: no test loads this file" for name in WINDOWS_FILES - files.keys()]
    return failures + check("windows", files)


def check(component: str, measured: Report) -> list[str]:
    failures: list[str] = []
    for kind in ("lines", "branches"):
        counts = [getattr(c, kind) for c in measured.values()]
        total = sum(map(len, counts))
        hit = sum(sum(c.values()) for c in counts)
        percent = 100 * hit / total if total else 100.0
        limit = LIMITS.get(f"{component} {kind}", 100.0)
        note = f"  (limit {limit}%)" if limit < 100 else ""
        print(f"{component:18} {kind:9} {hit:5}/{total:<5} {percent:6.2f}%{note}")
        if percent < limit:
            failures.append(f"{component}: {total - hit} {kind} not tested")
    for name, counted in sorted(measured.items()):
        if missed := [n for n, ran in counted.lines.items() if not ran]:
            print(f"  {name}: {ranges(missed)}")
        for (number, column, outcome), taken in sorted(counted.branches.items()):
            if not taken and counted.lines.get(number, True):
                at = f"{number}:{column}" if column else number
                print(f"  {name}:{at}: never {outcome}")
    return failures


def check_exclusions() -> list[str]:
    failures = []
    for component in SHIPPED:
        for path in sorted((ROOT / component).rglob("*")):
            marker = MARKERS.get(path.suffix)
            if marker is None or {"build", ".dart_tool"} & set(path.relative_to(ROOT).parts):
                continue
            for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
                found = marker.search(line)
                if found and len(re.findall(r"\w+", found["why"])) < 2:
                    failures.append(f"{path.relative_to(ROOT)}:{number}: say why this can't be tested, on the same line")
                elif found and path.suffix == ".dart" and re.search(r"[^\w\s]", found["why"]):
                    failures.append(f"{path.relative_to(ROOT)}:{number}: Dart only takes letters, digits and spaces here")
    return failures


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exclusions", action="store_true", help="only check that exclusions have reasons")
    parser.add_argument("--windows", action="store_true", help="check only what Linux doesn't build (needs --cpp)")
    parser.add_argument("--cpp", type=Path, help="cpp.json from llvm_report.py, with cpp.info beside it")
    parser.add_argument("--python", type=Path, help="coverage json")
    parser.add_argument("--dart", type=Path, help="lcov.info from flutter test --coverage --branch-coverage")
    args = parser.parse_args()

    failures = check_exclusions()
    if args.windows:
        failures += check_windows(cpp_report(args.cpp, windows=True))
    elif not args.exclusions:
        if not (args.cpp and args.python and args.dart):
            parser.error("--cpp, --python and --dart are all needed (or --windows, or --exclusions)")
        cpp = cpp_report(args.cpp, windows=False)
        failures += check_all(cpp | python_report(args.python) | dart_report(args.dart))
    for failure in failures:
        print(f"error: {failure}", file=sys.stderr)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
