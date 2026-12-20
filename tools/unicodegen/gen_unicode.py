#!/usr/bin/env python3
"""Generate the std.unicode property table from Python's Unicode database.

The output is ``libs/std/unicode/properties.bin`` (little-endian):
  - u32 category_range_count
  - category_range_count records of (u32 start, u8 category_id)
  - u32 combining_class_range_count
  - combining_class_range_count records of (u32 start, u32 end, u8 ccc)

Category ids follow ``CATEGORIES`` and must match ``GeneralCategory`` in
``libs/std/unicode.mu``. Non-zero combining classes are stored as inclusive
ranges; all other code points have combining class 0.
"""

from __future__ import annotations

import argparse
import hashlib
import struct
import sys
import unicodedata
from pathlib import Path

EXPECTED_UNICODE_VERSION = "15.0.0"
CATEGORIES = [
    "Lu", "Ll", "Lt", "Lm", "Lo",
    "Mn", "Mc", "Me",
    "Nd", "Nl", "No",
    "Pc", "Pd", "Ps", "Pe", "Pi", "Pf", "Po",
    "Sm", "Sc", "Sk", "So",
    "Zs", "Zl", "Zp",
    "Cc", "Cf", "Cs", "Co", "Cn",
]
MAX_CODEPOINT = 0x10FFFF


def build_table() -> bytes:
    version = unicodedata.unidata_version
    if version != EXPECTED_UNICODE_VERSION:
        raise SystemExit(
            f"unicodedata version {version} does not match expected "
            f"{EXPECTED_UNICODE_VERSION}"
        )
    category_ids = {name: index for index, name in enumerate(CATEGORIES)}
    category_ranges: list[tuple[int, int]] = []
    previous = -1
    for codepoint in range(MAX_CODEPOINT + 1):
        category = category_ids[unicodedata.category(chr(codepoint))]
        if category != previous:
            category_ranges.append((codepoint, category))
            previous = category

    combining_ranges: list[tuple[int, int, int]] = []
    current_start = -1
    current_value = 0
    for codepoint in range(MAX_CODEPOINT + 1):
        value = unicodedata.combining(chr(codepoint))
        if value != current_value:
            if current_value != 0 and current_start >= 0:
                combining_ranges.append((current_start, codepoint - 1, current_value))
            current_start = codepoint if value != 0 else -1
            current_value = value
    if current_value != 0 and current_start >= 0:
        combining_ranges.append((current_start, MAX_CODEPOINT, current_value))

    data = bytearray()
    data += struct.pack("<I", len(category_ranges))
    for start, category in category_ranges:
        data += struct.pack("<IB", start, category)
    data += struct.pack("<I", len(combining_ranges))
    for start, end, value in combining_ranges:
        data += struct.pack("<IIB", start, end, value)
    return bytes(data)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true",
                        help="verify the committed table instead of writing it")
    args = parser.parse_args()

    root = Path(__file__).resolve().parents[2]
    output = root / "libs" / "std" / "unicode" / "properties.bin"
    data = build_table()
    digest = hashlib.sha256(data).hexdigest()
    print(f"Unicode {unicodedata.unidata_version}: {len(data)} bytes, "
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
