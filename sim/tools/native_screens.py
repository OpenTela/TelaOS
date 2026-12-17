#!/usr/bin/env python3
"""Capture the same simulator screens on both native runners and compare the results."""

import argparse
import json
import tempfile
from pathlib import Path

import sim_screens


def capture(checkout, build, out):
    binary = sim_screens.executable(build).resolve()
    if not binary.is_file():
        print(f"Simulator not found: {binary}")
        return False
    with tempfile.TemporaryDirectory() as work:
        work = Path(work)
        fixtures = sim_screens.styled_fixtures(checkout / "sim/tests/fixtures", work)
        runs = work / "runs"
        stopped = sim_screens.shoot(binary, [checkout / "data", fixtures], fixtures, out, runs)
        for app in stopped:
            log = (runs / f"{app}.log").read_text(encoding="utf-8")
            print(f"Screens failed to render for {app}\n" + "\n".join(log.splitlines()[-25:]))
    return not stopped


def widget_tree(path):
    tree = json.loads(path.read_text(encoding="utf-8"))
    # Allocation and stack measurements depend on the host ABI.
    tree.pop("mem", None)
    return tree


def compare(linux, windows):
    same = True
    for label, pattern, read in (
        ("PNG pixels", "*.png", sim_screens.read_png),
        ("Widget trees", "*.json", widget_tree),
    ):
        left, right = ({p.name for p in root.glob(pattern) if not p.name.endswith(".idle.json")}
                       for root in (linux, windows))
        names = left | right
        different = []
        for name in sorted(names):
            if name not in left:
                different.append(f"{name} missing on Linux")
            elif name not in right:
                different.append(f"{name} missing on Windows")
            elif read(linux / name) != read(windows / name):
                different.append(f"{name} differs")
        print(f"{label}: {len(names) - len(different)}/{len(names)} match")
        for entry in different:
            print(f"  {entry}")
        same = same and bool(names) and not different
    return same


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    collect = commands.add_parser("capture")
    collect.add_argument("--checkout", type=Path, default=Path.cwd())
    collect.add_argument("--build", type=Path, required=True)
    collect.add_argument("--out", type=Path, required=True)
    check = commands.add_parser("compare")
    check.add_argument("linux", type=Path)
    check.add_argument("windows", type=Path)
    args = parser.parse_args()
    if args.command == "capture":
        return 0 if capture(args.checkout, args.build, args.out) else 1
    return 0 if compare(args.linux, args.windows) else 1


if __name__ == "__main__":
    raise SystemExit(main())
