#!/usr/bin/env python3
"""Regenerate the staged macOS/libSystem cstd units.

Runs on macOS (Apple clang) or any host with a macOS SDK; clang's AST JSON
replaces gcc's -aux-info for the declaration surface.
"""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent

UNITS = [
    "stdio",
    "stdlib",
    "string",
    "math",
    "time",
    "ctype",
    "locale",
    "signal",
    "wchar",
    "wctype",
    "fenv",
    "inttypes",
    "errno",
    "limits",
    "stdint",
    "floats",
]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--cc", default="clang", help="macOS C compiler")
    parser.add_argument("--out", default=str(HERE / "out" / "macos"))
    args = parser.parse_args()

    out = Path(args.out)
    (out / "cstd").mkdir(parents=True, exist_ok=True)
    generated = HERE / "generated"
    generated.mkdir(exist_ok=True)

    constants = json.loads((HERE / "constants.json").read_text(encoding="utf-8"))
    for unit in constants.get("units", {}):
        subprocess.run(
            [
                sys.executable,
                str(HERE / "gen_consts.py"),
                "--unit",
                unit,
                "--os",
                "macos",
                "--gcc",
                args.cc,
                "--out",
                str(generated / ("%s.macos.consts.mu" % unit)),
            ],
            check=True,
        )

    subprocess.run(
        [
            sys.executable,
            str(HERE / "gen_defs.py"),
            "--gcc",
            args.cc,
            "--out-defs",
            str(out / "cstd" / "defs.mu"),
            "--out-stdint",
            str(generated / "stdint.macos.types.mu"),
        ],
        check=True,
    )

    for unit in UNITS:
        subprocess.run(
            [
                sys.executable,
                str(HERE / "extract_clang.py"),
                "--unit",
                unit,
                "--os",
                "macos",
                "--clang",
                args.cc,
                "--out",
                str(out / (unit + ".json")),
                "--mu",
                str(out / "cstd" / (unit + ".mu")),
            ],
            check=True,
        )
    print("staged %d units in %s" % (len(UNITS), out))
    return 0


if __name__ == "__main__":
    sys.exit(main())