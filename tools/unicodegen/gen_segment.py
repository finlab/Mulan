#!/usr/bin/env python3
"""Generate the std.unicode.segment property table.

The output is ``libs/std/unicode/segment.bin`` (little-endian):
  - Grapheme_Cluster_Break block:
      u32 count, records (u32 start, u32 end, u8 property_id)
  - Word_Break block (same layout)
  - Sentence_Break block (same layout)
  - Extended_Pictographic ranges:
      u32 count, records (u32 start, u32 end)

Ranges are inclusive and sorted by start. Property ids follow ``GCB_VALUES``,
``WB_VALUES``, and ``SB_VALUES`` and must match the enums in
``libs/std/unicode/segment.mu``.

Input is ``tools/unicodegen/ucd/segmentation-15.0.0.txt``, a compact range
extract of Unicode 15.0.0 GraphemeBreakProperty.txt, WordBreakProperty.txt,
SentenceBreakProperty.txt, and emoji-data.txt (source checksums are recorded
in that file's header).
"""

from __future__ import annotations

import argparse
import hashlib
import struct
import sys
from pathlib import Path

EXPECTED_UNICODE_VERSION = "15.0.0"
DATA_NAME = "segmentation-15.0.0.txt"

GCB_VALUES = [
    "Other", "CR", "LF", "Control", "Extend", "ZWJ", "Regional_Indicator",
    "Prepend", "SpacingMark", "L", "V", "T", "LV", "LVT",
]
WB_VALUES = [
    "Other", "CR", "LF", "Newline", "Extend", "Format", "ZWJ",
    "Regional_Indicator", "Katakana", "Hebrew_Letter", "ALetter",
    "Single_Quote", "Double_Quote", "MidNumLet", "MidLetter", "MidNum",
    "Numeric", "ExtendNumLet", "WSegSpace",
]
SB_VALUES = [
    "Other", "CR", "LF", "Extend", "Sep", "Format", "Sp", "Lower", "Upper",
    "OLetter", "Numeric", "ATerm", "SContinue", "STerm", "Close",
]


def load_data(path: Path):
    version = None
    ranges = {"GCB": [], "WB": [], "SB": [], "ExtPict": []}
    for line in path.read_text(encoding="utf-8").splitlines():
        if line.startswith("# unicode-version:"):
            version = line.split(":", 1)[1].strip()
            continue
        if line.startswith("#") or not line.strip():
            continue
        parts = line.split()
        kind = parts[0]
        if kind not in ranges:
            raise SystemExit(f"unknown kind {kind!r} in {path}")
        start = int(parts[1], 16)
        end = int(parts[2], 16)
        prop = "Extended_Pictographic" if kind == "ExtPict" else parts[3]
        ranges[kind].append((start, end, prop))
    if version != EXPECTED_UNICODE_VERSION:
        raise SystemExit(
            f"data version {version} does not match expected "
            f"{EXPECTED_UNICODE_VERSION}"
        )
    return ranges


def check_ranges(kind: str, records):
    records.sort(key=lambda record: record[0])
    previous_end = -1
    for start, end, _ in records:
        if start > end:
            raise SystemExit(f"{kind}: invalid range {start:X}..{end:X}")
        if start <= previous_end:
            raise SystemExit(f"{kind}: overlapping range at U+{start:X}")
        previous_end = end


def build_block(records, ids, kind):
    check_ranges(kind, records)
    out = bytearray()
    out.extend(struct.pack("<I", len(records)))
    for start, end, prop in records:
        if prop not in ids:
            raise SystemExit(f"{kind}: unknown property {prop!r}")
        out.extend(struct.pack("<IIB", start, end, ids[prop]))
    return bytes(out)


def build_table(data_path: Path) -> bytes:
    ranges = load_data(data_path)
    data = bytearray()
    data += build_block(ranges["GCB"], {v: i for i, v in enumerate(GCB_VALUES)}, "GCB")
    data += build_block(ranges["WB"], {v: i for i, v in enumerate(WB_VALUES)}, "WB")
    data += build_block(ranges["SB"], {v: i for i, v in enumerate(SB_VALUES)}, "SB")
    ext_pict = ranges["ExtPict"]
    check_ranges("ExtPict", ext_pict)
    data += struct.pack("<I", len(ext_pict))
    for start, end, _ in ext_pict:
        data += struct.pack("<II", start, end)
    return bytes(data)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true",
                        help="verify the committed table instead of writing it")
    args = parser.parse_args()

    root = Path(__file__).resolve().parents[2]
    data_path = Path(__file__).resolve().parent / "ucd" / DATA_NAME
    output = root / "libs" / "std" / "unicode" / "segment.bin"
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
