#!/usr/bin/env python3
"""Install one generated target arm into the committed cstd tree.

Used by CI and by hand when an arm has to be refreshed from a real machine: the
repository ships the arms for every supported (OS, architecture) pair; the
target runner regenerates its arm and installs it into the workspace before
building the test suite. The merged file is deduplicated again, so the
committed layout stays stable. The resulting files are uploaded as an artifact
for review/commit.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

from merge import (VARIANTS, evaluate_unit, merge_arms, split_arm,  # noqa: E402
                   split_full, split_header, verify_round_trip)

OS_NAMES = {"windows": "Windows", "linux": "Linux", "macos": "MacOS"}


def staged_body(path: Path, os_name: str) -> list[str]:
    if path.name == "defs.mu":
        return split_full(path)[1]
    return split_arm(path, os_name)[1]


def install(base_path: Path, body: list[str], variant: tuple[str, str],
            os_error: str) -> None:
    lines = base_path.read_text(encoding="utf-8").splitlines()
    header, header_len = split_header(lines)
    bodies = {candidate: evaluate_unit(lines, header_len, candidate[0], candidate[1])
              for candidate in VARIANTS}
    bodies[variant] = body
    merged = merge_arms(list(header), list(VARIANTS), bodies,
                        "cstd.%s: %s" % (base_path.stem, os_error))
    verify_round_trip(merged, len(header), list(VARIANTS), bodies, os_error)
    base_path.write_text("\n".join(merged) + "\n", encoding="utf-8", newline="\n")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--platform", default="macos", choices=sorted(OS_NAMES))
    parser.add_argument("--arch", default="AArch64",
                        help="target architecture (X86_64 or AArch64)")
    parser.add_argument("--staged", default=None,
                        help="generated unit directory (default: out/<platform>/cstd)")
    parser.add_argument("--libs", default=str(HERE.parents[1] / "libs" / "cstd"))
    parser.add_argument("--os-error", default="no arm for this target")
    args = parser.parse_args()

    os_name = OS_NAMES[args.platform]
    variant = (os_name, args.arch)
    if variant not in VARIANTS:
        raise SystemExit("unsupported target %s/%s" % variant)
    staged = Path(args.staged) if args.staged else HERE / "out" / args.platform / "cstd"
    libs = Path(args.libs)
    count = 0
    for path in sorted(staged.glob("*.mu")):
        base = libs / path.name
        if not base.exists():
            raise SystemExit("missing base unit: " + str(base))
        install(base, staged_body(path, os_name), variant, args.os_error)
        count += 1
    print("installed %d %s/%s arms into %s" % (count, variant[0], variant[1], libs))
    return 0


if __name__ == "__main__":
    sys.exit(main())
