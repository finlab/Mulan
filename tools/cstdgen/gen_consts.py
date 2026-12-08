#!/usr/bin/env python3
"""Generate the curated C99 macro constants for one cstd unit.

Macros are not declarations: the only reliable way to get their value under the
platform's real headers is to compile and run a probe.  The emitted fragment is
inserted inside the unit's platform arm by extract_gcc.py.
"""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent

INT_TYPES = {
    "int",
    "uint",
    "long",
    "ulong",
    "int8",
    "uint8",
    "int16",
    "uint16",
    "int32",
    "uint32",
    "int64",
    "uint64",
    "intptr",
    "uintptr",
    "ptrdiff",
    "size",
    "wchar",
    "wint",
    "intfast16",
    "uintfast16",
    "intfast32",
    "uintfast32",
}

UNSIGNED = {
    "uint",
    "ulong",
    "uint8",
    "uint16",
    "uint32",
    "uint64",
    "uintptr",
    "size",
    "uintfast16",
    "uintfast32",
}


def mulan_type(kind: str, os_name: str) -> str:
    if kind == "long":
        return "int" if os_name == "windows" else "long"
    if kind == "ulong":
        return "uint" if os_name == "windows" else "ulong"
    if kind in ("intfast16", "intfast32"):
        if os_name == "windows":
            return "short" if kind == "intfast16" else "int"
        return "long"
    if kind in ("uintfast16", "uintfast32"):
        if os_name == "windows":
            return "ushort" if kind == "uintfast16" else "uint"
        return "ulong"
    return {
        "int": "int",
        "uint": "uint",
        "int8": "char",
        "uint8": "byte",
        "int16": "short",
        "uint16": "ushort",
        "int32": "int",
        "uint32": "uint",
        "int64": "long",
        "uint64": "ulong",
        "intptr": "isize",
        "uintptr": "usize",
        "ptrdiff": "isize",
        "size": "size_t",
        "wchar": "wchar_t",
        "wint": "wint_t",
        "double": "double",
    }[kind]


def literal(kind: str, value: str) -> str:
    if value == "-9223372036854775808":
        return "(-9223372036854775807 - 1)"
    if value == "-2147483648":
        return "(-2147483647 - 1)"
    return value


def build_probe(header: str, entries: list[dict]) -> str:
    lines = ["#include <%s>" % header, "#include <stdio.h>", "int main(void) {"]
    for entry in entries:
        kind = entry["type"]
        name = entry["name"]
        if kind == "double":
            lines.append('  printf("%s\\t%%.17g\\n", (double)(%s));' % (name, name))
        elif kind in UNSIGNED:
            lines.append(
                '  printf("%s\\t%%llu\\n", (unsigned long long)(%s));' % (name, name)
            )
        else:
            lines.append('  printf("%s\\t%%lld\\n", (long long)(%s));' % (name, name))
    lines.append("  return 0;")
    lines.append("}")
    return "\n".join(lines) + "\n"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--unit", required=True)
    parser.add_argument("--os", required=True, choices=["windows", "linux", "macos"])
    parser.add_argument("--gcc", default="gcc")
    parser.add_argument("--manifest", default=str(HERE / "manifest.json"))
    parser.add_argument("--constants", default=str(HERE / "constants.json"))
    parser.add_argument("--out", required=True)
    args = parser.parse_args()

    manifest = json.loads(Path(args.manifest).read_text(encoding="utf-8"))
    constants = json.loads(Path(args.constants).read_text(encoding="utf-8"))
    if args.unit not in constants.get("units", {}):
        raise SystemExit("no constants for unit: " + args.unit)
    entries = [e for e in constants["units"][args.unit] if e["type"] != "skip"]
    if not entries:
        Path(args.out).parent.mkdir(parents=True, exist_ok=True)
        Path(args.out).write_text("", encoding="utf-8", newline="\n")
        return 0

    header = manifest["units"][args.unit]["header"]
    with tempfile.TemporaryDirectory() as temp:
        source = Path(temp) / "probe.c"
        exe = Path(temp) / "probe.exe"
        source.write_text(build_probe(header, entries), encoding="utf-8", newline="\n")
        built = subprocess.run(
            [args.gcc, "-std=c99", str(source), "-o", str(exe)],
            capture_output=True,
            text=True,
        )
        if built.returncode != 0:
            raise SystemExit(
                "probe compile failed for %s:\n%s\n%s"
                % (args.unit, built.stdout, built.stderr)
            )
        ran = subprocess.run([str(exe)], capture_output=True, text=True)
        if ran.returncode != 0:
            raise SystemExit("probe run failed for %s" % args.unit)
        values: dict[str, str] = {}
        for line in ran.stdout.splitlines():
            name, _, value = line.partition("\t")
            values[name] = value

    lines = ["    // generated constants from <%s>" % header]
    missing = []
    for entry in entries:
        name = entry["name"]
        if name not in values:
            missing.append(name)
            continue
        lines.append(
            "    public const %s %s = %s;"
            % (mulan_type(entry["type"], args.os), name, literal(entry["type"], values[name]))
        )
    if missing:
        raise SystemExit("probe did not report: " + ", ".join(missing))

    Path(args.out).parent.mkdir(parents=True, exist_ok=True)
    Path(args.out).write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    print("%s: %d constants" % (args.unit, len(values)))
    return 0


if __name__ == "__main__":
    sys.exit(main())