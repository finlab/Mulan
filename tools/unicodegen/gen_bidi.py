#!/usr/bin/env python3
"""Generate the std.unicode.bidi property table.

The output is ``libs/std/unicode/bidi.bin`` (little-endian):
  - Bidi_Class block:
      u32 count, records (u32 start, u32 end, u8 class_id)
  - Paired bracket block:
      u32 count, records (u32 cp, u32 self_key, u32 pair_key, u8 is_open)
  - Mirroring block:
      u32 count, records (u32 cp, u32 mirror)

Ranges are inclusive and sorted by start. Class ids follow ``CLASSES`` and must
match ``BidiClass`` in ``libs/std/unicode/bidi.mu``. Bracket ``self_key`` and
``pair_key`` are the canonical (NFD) single-code-point equivalents used by
BD16 canonical-equivalence matching.

Input is ``tools/unicodegen/ucd/bidi-15.0.0.txt``, a compact extract of
Unicode 15.0.0 DerivedBidiClass.txt (with @missing defaults resolved),
BidiBrackets.txt, and BidiMirroring.txt; source checksums are recorded in its
header.
"""

from __future__ import annotations

import argparse
import hashlib
import struct
import sys
from pathlib import Path

EXPECTED_UNICODE_VERSION = "15.0.0"
DATA_NAME = "bidi-15.0.0.txt"
CLASSES = [
    "L", "R", "AL", "EN", "ES", "ET", "AN", "CS", "NSM", "BN", "B", "S",
    "WS", "ON", "LRE", "LRO", "RLE", "RLO", "PDF", "LRI", "RLI", "FSI", "PDI",
]
CLASS_IDS = {name: index for index, name in enumerate(CLASSES)}


def load_data(path: Path):
    version = None
    bc = []
    brackets = []
    mirrors = []
    for line in path.read_text(encoding="utf-8").splitlines():
        if line.startswith("# unicode-version:"):
            version = line.split(":", 1)[1].strip()
            continue
        if line.startswith("#") or not line.strip():
            continue
        parts = line.split()
        kind = parts[0]
        if kind == "BC":
            bc.append((int(parts[1], 16), int(parts[2], 16), parts[3]))
        elif kind == "BR":
            brackets.append((int(parts[1], 16), int(parts[2], 16),
                             int(parts[3], 16), 1 if parts[4] == "o" else 0))
        elif kind == "MG":
            mirrors.append((int(parts[1], 16), int(parts[2], 16)))
        else:
            raise SystemExit(f"unknown record {kind!r}")
    if version != EXPECTED_UNICODE_VERSION:
        raise SystemExit(
            f"data version {version} does not match expected "
            f"{EXPECTED_UNICODE_VERSION}"
        )
    return bc, brackets, mirrors


def build_table(data_path: Path) -> bytes:
    bc, brackets, mirrors = load_data(data_path)
    bc.sort(key=lambda record: record[0])
    brackets.sort(key=lambda record: record[0])
    mirrors.sort(key=lambda record: record[0])
    data = bytearray()

    data.extend(struct.pack("<I", len(bc)))
    for start, end, cls in bc:
        if cls not in CLASS_IDS:
            raise SystemExit(f"unknown Bidi_Class {cls!r}")
        data.extend(struct.pack("<IIB", start, end, CLASS_IDS[cls]))

    data.extend(struct.pack("<I", len(brackets)))
    for cp, self_key, pair_key, is_open in brackets:
        data.extend(struct.pack("<IIIB", cp, self_key, pair_key, is_open))

    data.extend(struct.pack("<I", len(mirrors)))
    for cp, mirror in mirrors:
        data.extend(struct.pack("<II", cp, mirror))
    return bytes(data)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true",
                        help="verify the committed table instead of writing it")
    args = parser.parse_args()

    root = Path(__file__).resolve().parents[2]
    data_path = Path(__file__).resolve().parent / "ucd" / DATA_NAME
    output = root / "libs" / "std" / "unicode" / "bidi.bin"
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
