#!/usr/bin/env python3
"""Install a generated macOS arm into the committed cstd tree.

Used by CI: the repository ships Windows/Linux (and previously committed macOS)
arms; the macOS runner regenerates the arm and installs it into the workspace
before building the test suite. The merged file is deduplicated again, so the
committed layout stays stable. The resulting files are uploaded as an artifact
for review/commit.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

from merge import (evaluate_arm, merge_arms, split_arm, split_full,  # noqa: E402
                   split_header, verify_round_trip)

PLATFORMS = ("Windows", "Linux", "MacOS")


def macos_body(path: Path, is_defs: bool) -> list[str]:
    if is_defs:
        return split_full(path)[1]
    return split_arm(path, "MacOS")[1]


def install(base_path: Path, body: list[str], os_error: str) -> None:
    lines = base_path.read_text(encoding="utf-8").splitlines()
    header, header_len = split_header(lines)
    bodies = {"Windows": evaluate_arm(lines, "Windows", header_len),
              "Linux": evaluate_arm(lines, "Linux", header_len),
              "MacOS": body}
    merged = merge_arms(list(header), list(PLATFORMS), bodies,
                        "cstd.%s: %s" % (base_path.stem, os_error))
    verify_round_trip(merged, len(header), list(PLATFORMS), bodies)
    base_path.write_text("\n".join(merged) + "\n", encoding="utf-8", newline="\n")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--macos", default=str(HERE / "out" / "macos" / "cstd"))
    parser.add_argument("--libs", default=str(HERE.parents[1] / "libs" / "cstd"))
    parser.add_argument("--os-error", default="no arm for this target")
    args = parser.parse_args()

    macos = Path(args.macos)
    libs = Path(args.libs)
    count = 0
    for path in sorted(macos.glob("*.mu")):
        base = libs / path.name
        if not base.exists():
            raise SystemExit("missing base unit: " + str(base))
        install(base, macos_body(path, path.name == "defs.mu"), args.os_error)
        count += 1
    print("installed %d macOS arms into %s" % (count, libs))
    return 0


if __name__ == "__main__":
    sys.exit(main())
