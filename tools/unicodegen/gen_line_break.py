#!/usr/bin/env python3
"""Generate the std.unicode.line_break property table.

The output is ``libs/std/unicode/line_break.bin`` (little-endian):
  u32 count, records (u32 start, u32 end, u8 packed_property)

Ranges are inclusive and sorted by start. The property byte holds:
  bits 0..5: resolved Line_Break class id (see CLASSES)
  bit 6 (0x40): Extended_Pictographic & General_Category=Cn (LB30b)
  bit 7 (0x80): East_Asian_Width in {F, W, H} (LB30 OP/CP exclusion)

LB1 is resolved at generation time: AI/SG/XX -> AL; SA -> CM for Mn/Mc else
AL; CJ -> NS. Line_Break data comes from the compact pinned extract
``tools/unicodegen/ucd/linebreak-15.0.0.txt`` (source checksum in its header);
General_Category and East_Asian_Width come from Python 3.12's built-in
Unicode 15.0.0 database; Extended_Pictographic ranges come from the pinned
``tools/unicodegen/ucd/segmentation-15.0.0.txt``.
"""

from __future__ import annotations

import argparse
import hashlib
import struct
import sys
import unicodedata
from pathlib import Path

EXPECTED_UNICODE_VERSION = "15.0.0"
MAX_CODEPOINT = 0x10FFFF
LINEBREAK_NAME = "linebreak-15.0.0.txt"
SEGMENTATION_NAME = "segmentation-15.0.0.txt"

CLASSES = [
    "AL", "B2", "BA", "BB", "BK", "CB", "CM", "CL", "CP", "CR", "EB", "EM",
    "EX", "GL", "H2", "H3", "HL", "HY", "ID", "IN", "IS", "JL", "JT", "JV",
    "LF", "NL", "NS", "NU", "OP", "PO", "PR", "QU", "RI", "SP", "SY", "WJ",
    "ZW", "ZWJ",
]
CLASS_IDS = {name: index for index, name in enumerate(CLASSES)}
FLAG_EP_CN = 0x40
FLAG_EA_FWH = 0x80


def check_version() -> None:
    version = unicodedata.unidata_version
    if version != EXPECTED_UNICODE_VERSION:
        raise SystemExit(
            f"unicodedata version {version} does not match expected "
            f"{EXPECTED_UNICODE_VERSION}"
        )


def parse_linebreak(path: Path):
    version = None
    ranges = []
    for line in path.read_text(encoding="utf-8").splitlines():
        if line.startswith("# unicode-version:"):
            version = line.split(":", 1)[1].strip()
            continue
        if line.startswith("#") or not line.strip():
            continue
        parts = line.split()
        ranges.append((int(parts[0], 16), int(parts[1], 16), parts[2]))
    if version != EXPECTED_UNICODE_VERSION:
        raise SystemExit(
            f"line break data version {version} does not match expected "
            f"{EXPECTED_UNICODE_VERSION}"
        )
    return ranges


def parse_extpict(path: Path):
    version = None
    ranges = []
    for line in path.read_text(encoding="utf-8").splitlines():
        if line.startswith("# unicode-version:"):
            version = line.split(":", 1)[1].strip()
            continue
        if line.startswith("#") or not line.strip():
            continue
        parts = line.split()
        if parts[0] != "ExtPict":
            continue
        ranges.append((int(parts[1], 16), int(parts[2], 16)))
    if version != EXPECTED_UNICODE_VERSION:
        raise SystemExit(
            f"segmentation data version {version} does not match expected "
            f"{EXPECTED_UNICODE_VERSION}"
        )
    return ranges


def build_table(data_dir: Path) -> bytes:
    check_version()
    raw_ranges = parse_linebreak(data_dir / LINEBREAK_NAME)
    extpict_ranges = parse_extpict(data_dir / SEGMENTATION_NAME)
    raws = ["XX"] * (MAX_CODEPOINT + 1)
    for start, end, cls in raw_ranges:
        for cp in range(start, end + 1):
            raws[cp] = cls

    ext_index = 0
    packed_values = [0] * (MAX_CODEPOINT + 1)
    for cp in range(MAX_CODEPOINT + 1):
        raw = raws[cp]
        ch = chr(cp)
        category = unicodedata.category(ch)
        if raw in ("AI", "SG", "XX"):
            resolved = "AL"
        elif raw == "SA":
            resolved = "CM" if category in ("Mn", "Mc") else "AL"
        elif raw == "CJ":
            resolved = "NS"
        else:
            resolved = raw
        if resolved not in CLASS_IDS:
            raise SystemExit(f"unexpected class {resolved!r} at U+{cp:04X}")
        packed = CLASS_IDS[resolved]
        while ext_index < len(extpict_ranges) and extpict_ranges[ext_index][1] < cp:
            ext_index += 1
        if (ext_index < len(extpict_ranges)
                and extpict_ranges[ext_index][0] <= cp <= extpict_ranges[ext_index][1]
                and category == "Cn"):
            packed |= FLAG_EP_CN
        if resolved in ("OP", "CP") and unicodedata.east_asian_width(ch) in ("F", "W", "H"):
            packed |= FLAG_EA_FWH
        packed_values[cp] = packed

    ranges = []
    start = 0
    current = packed_values[0]
    for cp in range(1, MAX_CODEPOINT + 1):
        if packed_values[cp] != current:
            ranges.append((start, cp - 1, current))
            start = cp
            current = packed_values[cp]
    ranges.append((start, MAX_CODEPOINT, current))

    data = bytearray()
    data.extend(struct.pack("<I", len(ranges)))
    for first, last, packed in ranges:
        data.extend(struct.pack("<IIB", first, last, packed))
    return bytes(data)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true",
                        help="verify the committed table instead of writing it")
    args = parser.parse_args()

    root = Path(__file__).resolve().parents[2]
    data_dir = Path(__file__).resolve().parent / "ucd"
    output = root / "libs" / "std" / "unicode" / "line_break.bin"
    data = build_table(data_dir)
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
