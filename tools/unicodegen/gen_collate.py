#!/usr/bin/env python3
"""Generate the std.unicode.collate DUCET table.

The output is ``libs/std/unicode/collate.bin`` (little-endian):
  - single-code-point entries:
      u32 count, records (u32 codepoint, u16 ce_offset, u8 ce_count)
  - contraction entries (2 or 3 code points):
      u32 count, records (u32 cp0, u32 cp1, u32 cp2, u8 key_len,
                          u16 ce_offset, u8 ce_count)
      sorted lexicographically by the (cp0, ...) key
  - collation element pool:
      u32 count, records (u16 primary, u16 packed)
      packed = secondary (bits 0..8) | tertiary (bits 9..13)
               | variable (bit 14)
  - Siniform implicit-weight ranges (assigned code points only):
      u32 count, records (u32 start, u32 end, u32 base, u32 anchor)
  - core Han Unified_Ideograph ranges:
      u32 count, records (u32 start, u32 end)
  - other Han Unified_Ideograph ranges:
      u32 count, records (u32 start, u32 end)

``ce_offset`` is an index into the collation element pool. Input is the
pinned extract ``tools/unicodegen/ucd/collate-15.0.0.txt`` (Unicode 15.0.0
allkeys-15.0.0.txt entries/directives plus PropList.txt Unified_Ideograph
ranges; source SHA-256 checksums are recorded in its header).
"""

from __future__ import annotations

import argparse
import hashlib
import re
import struct
import sys
import unicodedata
from pathlib import Path

EXPECTED_UNICODE_VERSION = "15.0.0"
DATA_NAME = "collate-15.0.0.txt"
HEX_RANGE = re.compile(r"^([0-9A-Fa-f]+)\.\.([0-9A-Fa-f]+)$")
CE_PATTERN = re.compile(
    r"\[([.*])([0-9A-Fa-f]+)\.([0-9A-Fa-f]+)\.([0-9A-Fa-f]+)\]"
)
CORE_HAN_BLOCKS = [(0x4E00, 0x9FFF), (0xF900, 0xFAFF)]


def parse_entries(path: Path):
    version = None
    directives = []
    unified = []
    entries = []
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if line.startswith("@version"):
            fields = line.split()
            if len(fields) != 2:
                raise SystemExit(f"bad @version line: {line!r}")
            version = fields[1]
            continue
        if line.startswith("@implicitweights"):
            body = line[len("@implicitweights"):].strip()
            if ";" not in body:
                raise SystemExit(f"bad @implicitweights line: {line!r}")
            span, base_text = [part.strip() for part in body.split(";", 1)]
            match = HEX_RANGE.match(span)
            if not match:
                raise SystemExit(f"bad @implicitweights range: {line!r}")
            directives.append(
                (int(match.group(1), 16), int(match.group(2), 16),
                 int(base_text, 16))
            )
            continue
        if line.startswith("UI "):
            fields = line.split()
            if len(fields) != 3:
                raise SystemExit(f"bad UI line: {line!r}")
            unified.append((int(fields[1], 16), int(fields[2], 16)))
            continue
        if ";" not in line:
            raise SystemExit(f"bad entry line: {line!r}")
        key_text, ce_text = [part.strip() for part in line.split(";", 1)]
        key = [int(token, 16) for token in key_text.split()]
        if not 1 <= len(key) <= 3:
            raise SystemExit(f"unsupported key length in {line!r}")
        matches = list(CE_PATTERN.finditer(ce_text))
        if not matches:
            raise SystemExit(f"entry without collation elements: {line!r}")
        remainder = CE_PATTERN.sub("", ce_text).strip()
        if remainder:
            raise SystemExit(f"unsupported collation element syntax: {line!r}")
        ces = []
        for match in matches:
            variable = match.group(1) == "*"
            primary = int(match.group(2), 16)
            secondary = int(match.group(3), 16)
            tertiary = int(match.group(4), 16)
            if primary > 0xFFFF or secondary > 0x1FF or tertiary > 0x1F:
                raise SystemExit(f"weight out of range in {line!r}")
            if variable and primary == 0:
                raise SystemExit(f"variable element with zero primary: {line!r}")
            ces.append((variable, primary, secondary, tertiary))
        entries.append((key, ces))
    if version != EXPECTED_UNICODE_VERSION:
        raise SystemExit(
            f"data version {version} does not match expected "
            f"{EXPECTED_UNICODE_VERSION}"
        )
    if unicodedata.unidata_version != EXPECTED_UNICODE_VERSION:
        raise SystemExit(
            f"Python unicodedata version {unicodedata.unidata_version} "
            f"does not match expected {EXPECTED_UNICODE_VERSION}"
        )
    return directives, unified, entries


def contiguous_assigned(start: int, end: int):
    """Split [start, end] into ranges of assigned (general category != Cn)."""
    ranges = []
    current = None
    for cp in range(start, end + 1):
        if unicodedata.category(chr(cp)) != "Cn":
            if current is None:
                current = [cp, cp]
            else:
                current[1] = cp
        elif current is not None:
            ranges.append((current[0], current[1]))
            current = None
    if current is not None:
        ranges.append((current[0], current[1]))
    return ranges


def intersect_ranges(ranges, bounds):
    result = []
    for start, end in ranges:
        for b_start, b_end in bounds:
            lo = max(start, b_start)
            hi = min(end, b_end)
            if lo <= hi:
                result.append((lo, hi))
    return sorted(result)


def subtract_ranges(ranges, removed):
    result = []
    for start, end in ranges:
        pieces = [(start, end)]
        for r_start, r_end in removed:
            next_pieces = []
            for p_start, p_end in pieces:
                if r_end < p_start or r_start > p_end:
                    next_pieces.append((p_start, p_end))
                    continue
                if r_start > p_start:
                    next_pieces.append((p_start, min(p_end, r_start - 1)))
                if r_end < p_end:
                    next_pieces.append((max(p_start, r_end + 1), p_end))
            pieces = [p for p in next_pieces if p[0] <= p[1]]
        result.extend(pieces)
    return sorted(result)


def build_table(data_path: Path) -> bytes:
    directives, unified, entries = parse_entries(data_path)

    singles = sorted(
        [(key[0], ces) for key, ces in entries if len(key) == 1],
        key=lambda item: item[0],
    )
    multis = sorted(
        [(key, ces) for key, ces in entries if len(key) > 1],
        key=lambda item: tuple(item[0]),
    )
    seen = set()
    for key, _ in entries:
        key_tuple = tuple(key)
        if key_tuple in seen:
            raise SystemExit(f"duplicate DUCET key {key}")
        seen.add(key_tuple)

    ce_pool = []
    single_records = []
    for cp, ces in singles:
        if len(ces) > 0xFF or len(ce_pool) > 0xFFFF:
            raise SystemExit("single entry overflow")
        offset = len(ce_pool)
        for variable, primary, secondary, tertiary in ces:
            packed = secondary | (tertiary << 9) | ((1 if variable else 0) << 14)
            ce_pool.append((primary, packed))
        single_records.append((cp, offset, len(ces)))

    multi_records = []
    for key, ces in multis:
        if len(ce_pool) > 0xFFFF or len(ces) > 0xFF:
            raise SystemExit("contraction entry overflow")
        offset = len(ce_pool)
        for variable, primary, secondary, tertiary in ces:
            packed = secondary | (tertiary << 9) | ((1 if variable else 0) << 14)
            ce_pool.append((primary, packed))
        padded = key + [0] * (3 - len(key))
        multi_records.append((padded[0], padded[1], padded[2], len(key),
                              offset, len(ces)))

    # Maximum collation elements per consumed code point bounds the key arrays
    # in collate.mu (currently 18).
    for key, ces in entries:
        if len(ces) > 18 * len(key):
            raise SystemExit(f"collation element expansion exceeds bound: {key}")

    # Siniform implicit weights: assigned code points in directive ranges.
    # Directives that share a base use the earliest range start as the anchor.
    base_anchor = {}
    for start, _end, base in directives:
        if base not in base_anchor or start < base_anchor[base]:
            base_anchor[base] = start
    siniform = []
    for start, end, base in directives:
        anchor = base_anchor[base]
        if start < anchor or end - anchor > 0x7FFF:
            raise SystemExit(f"siniform range out of anchor span: {start:X}")
        for r_start, r_end in contiguous_assigned(start, end):
            if r_end - anchor > 0x7FFF:
                raise SystemExit(f"siniform range out of anchor span: {r_end:X}")
            siniform.append((r_start, r_end, base, anchor))
    siniform.sort(key=lambda record: record[0])

    core_han = intersect_ranges(unified, CORE_HAN_BLOCKS)
    other_han = subtract_ranges(unified, core_han)

    data = bytearray()
    data.extend(struct.pack("<I", len(single_records)))
    for cp, offset, count in single_records:
        data.extend(struct.pack("<IHB", cp, offset, count))
    data.extend(struct.pack("<I", len(multi_records)))
    for cp0, cp1, cp2, key_len, offset, count in multi_records:
        data.extend(struct.pack("<IIIBHB", cp0, cp1, cp2, key_len,
                                offset, count))
    data.extend(struct.pack("<I", len(ce_pool)))
    for primary, packed in ce_pool:
        data.extend(struct.pack("<HH", primary, packed))
    data.extend(struct.pack("<I", len(siniform)))
    for start, end, base, anchor in siniform:
        data.extend(struct.pack("<IIII", start, end, base, anchor))
    data.extend(struct.pack("<I", len(core_han)))
    for start, end in core_han:
        data.extend(struct.pack("<II", start, end))
    data.extend(struct.pack("<I", len(other_han)))
    for start, end in other_han:
        data.extend(struct.pack("<II", start, end))
    return bytes(data)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true",
                        help="verify the committed table instead of writing it")
    args = parser.parse_args()

    root = Path(__file__).resolve().parents[2]
    data_path = Path(__file__).resolve().parent / "ucd" / DATA_NAME
    output = root / "libs" / "std" / "unicode" / "collate.bin"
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
