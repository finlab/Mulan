#!/usr/bin/env python3
"""Generate the std.locale case-mapping property table.

The output is ``libs/std/locale/case.bin`` (little-endian):
  - Soft_Dotted block: u32 count, records (u32 start, u32 end) inclusive,
    sorted by start.

Input is ``tools/localegen/ucd/soft-dotted-15.0.0.txt``, a compact extract of
Unicode 15.0.0 PropList.txt; the source SHA-256 checksum is recorded in its
header.
"""

from __future__ import annotations

import argparse
import hashlib
import struct
import sys
from pathlib import Path

EXPECTED_UNICODE_VERSION = "15.0.0"
DATA_NAME = "soft-dotted-15.0.0.txt"


def load_ranges(path: Path):
    version = None
    ranges = []
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line:
            continue
        if line.startswith("# unicode-version:"):
            version = line.split(":", 1)[1].strip()
            continue
        if line.startswith("#"):
            continue
        fields = line.split()
        if len(fields) != 2:
            raise SystemExit(f"bad range line: {line!r}")
        start = int(fields[0], 16)
        end = int(fields[1], 16)
        if start > end:
            raise SystemExit(f"reversed range: {line!r}")
        ranges.append((start, end))
    if version != EXPECTED_UNICODE_VERSION:
        raise SystemExit(
            f"data version {version} does not match expected "
            f"{EXPECTED_UNICODE_VERSION}"
        )
    ranges.sort()
    for index in range(1, len(ranges)):
        if ranges[index][0] <= ranges[index - 1][1]:
            raise SystemExit(f"overlapping range at index {index}")
    return ranges


def build_table(data_path: Path) -> bytes:
    ranges = load_ranges(data_path)
    data = bytearray()
    data.extend(struct.pack("<I", len(ranges)))
    for start, end in ranges:
        data.extend(struct.pack("<II", start, end))
    return bytes(data)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true",
                        help="verify the committed table instead of writing it")
    args = parser.parse_args()

    root = Path(__file__).resolve().parents[2]
    data_path = Path(__file__).resolve().parent / "ucd" / DATA_NAME
    output = root / "libs" / "std" / "locale" / "case.bin"
    data = build_table(data_path)
    digest = hashlib.sha256(data).hexdigest()
    print(f"Unicode {EXPECTED_UNICODE_VERSION}: {len(data)} bytes, "
          f"sha256 {digest}")
    if args.check:
        if not output.exists() or output.read_bytes() != data:
            print(f"out of date: {output}", file=sys.stderr)
            return 1
        print("up to date")
        return 0
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(data)
    print(f"wrote {output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
