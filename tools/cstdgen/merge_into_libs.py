#!/usr/bin/env python3
"""Insert a generated macOS arm into the committed Windows+Linux cstd tree.

Used by CI: the repository ships Windows/Linux arms and an explicit macOS
#error; the macOS runner generates the missing arm and installs it into the
workspace before building the test suite.  The resulting files are uploaded as
an artifact for review/commit.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

from merge import split_arm, split_full  # noqa: E402


def macos_body(path: Path, is_defs: bool) -> list[str]:
    if is_defs:
        return split_full(path)[1]
    return split_arm(path, "MacOS")[1]


def install(base_path: Path, body: list[str]) -> None:
    lines = base_path.read_text(encoding="utf-8").splitlines()
    existing = next(
        (i for i, line in enumerate(lines)
         if line.startswith("#elif target_os == TargetOS.MacOS")),
        None,
    )
    if existing is not None:
        fallback = next(i for i, line in enumerate(lines) if line.startswith("#else {"))
        lines[existing:fallback] = ["#elif target_os == TargetOS.MacOS {"] + body + ["}"]
    else:
        fallback = next(i for i, line in enumerate(lines) if line.startswith("#else {"))
        lines[fallback:fallback] = ["#elif target_os == TargetOS.MacOS {"] + body + ["}"]
    base_path.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--macos", default=str(HERE / "out" / "macos" / "cstd"))
    parser.add_argument("--libs", default=str(HERE.parents[1] / "libs" / "cstd"))
    args = parser.parse_args()

    macos = Path(args.macos)
    libs = Path(args.libs)
    count = 0
    for path in sorted(macos.glob("*.mu")):
        base = libs / path.name
        if not base.exists():
            raise SystemExit("missing base unit: " + str(base))
        install(base, macos_body(path, path.name == "defs.mu"))
        count += 1
    print("installed %d macOS arms into %s" % (count, libs))
    return 0


if __name__ == "__main__":
    sys.exit(main())