#!/usr/bin/env python3
"""Merge per-platform staged units into one source tree with #if arms.

macOS is not generated yet, so every merged unit ends with an explicit #error
for that target instead of silently using another platform's declarations.
"""

from __future__ import annotations

import argparse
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


def split_full(path: Path) -> tuple[list[str], list[str]]:
    """Split a single-platform unit (defs) into its header and body."""
    lines = path.read_text(encoding="utf-8").splitlines()
    for index, line in enumerate(lines):
        if line.startswith("use std.comptime;"):
            return lines[: index + 2], lines[index + 2 :]
    for index, line in enumerate(lines):
        if line.startswith("public unit;"):
            return lines[: index + 2], lines[index + 2 :]
    raise SystemExit("no unit header in " + str(path))


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--windows", default=str(HERE / "out" / "windows" / "cstd"))
    parser.add_argument("--linux", default=str(HERE / "out" / "linux" / "cstd"))
    parser.add_argument("--macos", default=str(HERE / "out" / "macos" / "cstd"))
    parser.add_argument("--out", default=str(HERE / "out" / "merged" / "cstd"))
    parser.add_argument("--os-error", default="macOS arm not generated yet")
    args = parser.parse_args()

    windows = Path(args.windows)
    linux = Path(args.linux)
    macos = Path(args.macos)
    has_macos = (macos / "defs.mu").exists()
    out = Path(args.out)
    out.mkdir(parents=True, exist_ok=True)

    for path in sorted(windows.glob("*.mu")):
        linux_path = linux / path.name
        if not linux_path.exists():
            raise SystemExit("missing Linux unit: " + str(linux_path))
        macos_path = macos / path.name
        if has_macos and not macos_path.exists():
            raise SystemExit("missing macOS unit: " + str(macos_path))
        if path.name == "defs.mu":
            header, win_body = split_full(path)
            _, linux_body = split_full(linux_path)
            macos_body = split_full(macos_path)[1] if has_macos else []
        else:
            header, win_body = split_arm(path, "Windows")
            _, linux_body = split_arm(linux_path, "Linux")
            macos_body = split_arm(macos_path, "MacOS")[1] if has_macos else []
        merged = list(header)
        merged.append("#if target_os == TargetOS.Windows {")
        merged.extend(win_body)
        merged.append("}")
        merged.append("#elif target_os == TargetOS.Linux {")
        merged.extend(linux_body)
        merged.append("}")
        if has_macos:
            merged.append("#elif target_os == TargetOS.MacOS {")
            merged.extend(macos_body)
            merged.append("}")
        merged.append("#else {")
        merged.append('    #error "cstd.%s: %s"' % (path.stem, args.os_error))
        merged.append("}")
        merged.append("")
        (out / path.name).write_text("\n".join(merged), encoding="utf-8", newline="\n")

    print("merged %d units into %s" % (len(list(out.glob('*.mu'))), out))
    return 0


if __name__ == "__main__":
    sys.exit(main())