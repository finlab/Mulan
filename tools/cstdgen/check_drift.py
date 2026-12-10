#!/usr/bin/env python3
"""Fail when a freshly generated target arm diverges from the committed cstd.

The committed `libs/cstd` units are deduplicated across targets. CI regenerates
one target's staged units (the host compiler's OS and architecture), replaces
that target's arm in a copy of the committed merge, re-runs the deduplication,
and compares the result with the committed file. Any drift (header change,
signature change, constant change) shows up as a diff.
"""

from __future__ import annotations

import argparse
import difflib
import platform
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

from merge import (VARIANTS, evaluate_unit, merge_arms, split_arm,  # noqa: E402
                   split_full, split_header, verify_round_trip)

OS_NAMES = {"windows": "Windows", "linux": "Linux", "macos": "MacOS"}
ARCH_NAMES = {"x86_64": "X86_64", "amd64": "X86_64",
              "aarch64": "AArch64", "arm64": "AArch64"}


def host_arch() -> str:
    machine = platform.machine().lower()
    return ARCH_NAMES.get(machine, machine)


def staged_body(path: Path, os_name: str) -> list[str]:
    if path.name == "defs.mu":
        return split_full(path)[1]
    return split_arm(path, os_name)[1]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--platform", required=True, choices=sorted(OS_NAMES))
    parser.add_argument("--arch", default=None,
                        help="target architecture (default: host, e.g. X86_64)")
    parser.add_argument("--staged", default=None,
                        help="generated unit directory (default: out/<platform>/cstd)")
    parser.add_argument("--libs", default=str(HERE.parents[1] / "libs" / "cstd"))
    args = parser.parse_args()

    os_name = OS_NAMES[args.platform]
    arch_name = args.arch or host_arch()
    variant = (os_name, arch_name)
    if variant not in VARIANTS:
        raise SystemExit("unsupported target %s/%s" % variant)
    staged = Path(args.staged) if args.staged else HERE / "out" / args.platform / "cstd"
    libs = Path(args.libs)
    failures = 0

    for path in sorted(staged.glob("*.mu")):
        base = libs / path.name
        if not base.exists():
            print("missing committed unit: %s" % base)
            failures += 1
            continue
        lines = base.read_text(encoding="utf-8").splitlines()
        header, header_len = split_header(lines)
        bodies = {candidate: evaluate_unit(lines, header_len, candidate[0],
                                           candidate[1])
                  for candidate in VARIANTS}
        bodies[variant] = staged_body(path, os_name)
        merged = merge_arms(list(header), list(VARIANTS), bodies,
                            "cstd.%s: no arm for this target" % path.stem)
        verify_round_trip(merged, len(header), list(VARIANTS), bodies)
        if merged != lines:
            failures += 1
            diff = difflib.unified_diff(lines, merged, fromfile="committed/" + path.name,
                                        tofile="generated/" + path.name, lineterm="")
            print("\n".join(diff))

    if failures:
        print("\n%d unit(s) drifted; regenerate and commit libs/cstd" % failures)
        return 1
    print("%s/%s cstd arm matches the committed units" % variant)
    return 0


if __name__ == "__main__":
    sys.exit(main())
