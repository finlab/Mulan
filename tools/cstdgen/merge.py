#!/usr/bin/env python3
"""Merge per-platform staged units into one source tree with #if arms.

macOS is not generated yet, so every merged unit ends with an explicit #error
for that target instead of silently using another platform's declarations.
"""

from __future__ import annotations

import argparse
import shutil
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent


def split_arm(path: Path, os_name: str) -> tuple[list[str], list[str]]:
    lines = path.read_text(encoding="utf-8").splitlines()
    marker = "#if target_os == TargetOS.%s {" % os_name
    start = next((i for i, line in enumerate(lines) if line.startswith(marker)), None)
    if start is None:
        raise SystemExit("no %s arm in %s" % (os_name, path))
    body: list[str] = []
    for line in lines[start + 1 :]:
        if line == "}":
            break
        body.append(line)
    return lines[:start], body


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--windows", default=str(HERE / "out" / "windows" / "cstd"))
    parser.add_argument("--linux", default=str(HERE / "out" / "linux" / "cstd"))
    parser.add_argument("--out", default=str(HERE / "out" / "merged" / "cstd"))
    parser.add_argument("--os-error", default="macOS arm not generated yet")
    args = parser.parse_args()

    windows = Path(args.windows)
    linux = Path(args.linux)
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)

    for path in sorted(windows.glob("*.mu")):
        if path.name == "defs.mu":
            continue
        linux_path = linux / path.name
        if not linux_path.exists():
            raise SystemExit("missing Linux unit: " + str(linux_path))
        header, win_body = split_arm(path, "Windows")
        _, linux_body = split_arm(linux_path, "Linux")
        merged = list(header)
        merged.append("#if target_os == TargetOS.Windows {")
        merged.extend(win_body)
        merged.append("}")
        merged.append("#elif target_os == TargetOS.Linux {")
        merged.extend(linux_body)
        merged.append("}")
        merged.append("#else {")
        merged.append('    #error "cstd.%s: %s"' % (path.stem, args.os_error))
        merged.append("}")
        merged.append("")
        (out / path.name).write_text("\n".join(merged), encoding="utf-8", newline="\n")

    shutil.copy2(windows / "defs.mu", out / "defs.mu")
    print("merged %d units into %s" % (len(list(out.glob('*.mu'))) - 1, out))
    return 0


if __name__ == "__main__":
    sys.exit(main())