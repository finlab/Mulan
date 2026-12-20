#!/usr/bin/env python3
"""Generate the std.unicode.normalize data table from Python's Unicode database.

The output is ``libs/std/unicode/normalize.bin`` (little-endian):
  - canonical decomposition block:
      u32 record_count, records (u32 source, u32 offset, u32 length),
      u32 pool_count, u32 pool[pool_count]
  - compatibility decomposition block (same layout): full NFKD decompositions
    for code points where NFKD differs from NFD
  - composition block:
      u32 pair_count, records (u32 starter, u32 second, u32 composite)
  - quick-check blocks in NormalizationForm order (Nfc, Nfd, Nfkc, Nfkd):
      u32 no_count, ranges (u32 start, u32 end),
      u32 maybe_count, ranges (u32 start, u32 end)

Decompositions are stored fully recursively (Hangul syllables are algorithmic
and excluded from the tables). Mappings come from Python 3.12's built-in
``unicodedata`` (UCD 15.0.0; ``normalize('NFD'/'NFKD', ...)`` and
``decomposition``). Composition pairs are the canonical two-code-point
decompositions for which ``normalize('NFC', a + b)`` yields the composite,
which excludes Full_Composition_Exclusion entries. Quick_Check = No is
``not is_normalized(form, chr(cp))``; Quick_Check = Maybe (NFC/NFKC only) is
the set of composition second elements plus the Hangul V/T jamo ranges.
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
HANGUL_SBASE = 0xAC00
HANGUL_SCOUNT = 11172
HANGUL_VBASE = 0x1161
HANGUL_VCOUNT = 21
HANGUL_TBASE = 0x11A7
HANGUL_TCOUNT = 27
FORMS = ("NFC", "NFD", "NFKC", "NFKD")


def check_version() -> None:
    version = unicodedata.unidata_version
    if version != EXPECTED_UNICODE_VERSION:
        raise SystemExit(
            f"unicodedata version {version} does not match expected "
            f"{EXPECTED_UNICODE_VERSION}"
        )


def codepoints():
    for cp in range(MAX_CODEPOINT + 1):
        if 0xD800 <= cp <= 0xDFFF:
            continue
        yield cp


def direct_canonical(cp: int):
    text = unicodedata.decomposition(chr(cp))
    if not text:
        return None
    parts = text.split()
    if parts[0].startswith("<"):
        return None
    return [int(part, 16) for part in parts]


def coalesce(values):
    ranges = []
    start = None
    previous = None
    for cp in values:
        if start is None:
            start = previous = cp
        elif cp == previous + 1:
            previous = cp
        else:
            ranges.append((start, previous))
            start = previous = cp
    if start is not None:
        ranges.append((start, previous))
    return ranges


def build_decomposition_table(mapping):
    records = []
    pool = []
    for cp, targets in mapping:
        offset = len(pool)
        pool.extend(targets)
        records.append((cp, offset, len(targets)))
    return records, pool


def build_table() -> bytes:
    check_version()
    canonical = []
    compat = []
    for cp in codepoints():
        if HANGUL_SBASE <= cp < HANGUL_SBASE + HANGUL_SCOUNT:
            continue
        ch = chr(cp)
        nfd = unicodedata.normalize("NFD", ch)
        nfkd = unicodedata.normalize("NFKD", ch)
        if nfd != ch:
            canonical.append((cp, [ord(c) for c in nfd]))
        if nfkd != nfd:
            compat.append((cp, [ord(c) for c in nfkd]))

    pairs = []
    for cp in codepoints():
        parts = direct_canonical(cp)
        if parts is None or len(parts) != 2:
            continue
        first, second = parts
        if unicodedata.normalize("NFC", chr(first) + chr(second)) == chr(cp):
            pairs.append((first, second, cp))
    pairs.sort()

    maybe_points = set(second for _, second, _ in pairs)
    maybe_points.update(range(HANGUL_VBASE, HANGUL_VBASE + HANGUL_VCOUNT))
    maybe_points.update(range(HANGUL_TBASE + 1, HANGUL_TBASE + HANGUL_TCOUNT + 1))
    maybe_ranges = coalesce(sorted(maybe_points))

    canonical_records, canonical_pool = build_decomposition_table(canonical)
    compat_records, compat_pool = build_decomposition_table(compat)

    data = bytearray()

    def emit_decomposition(records, pool):
        data.extend(struct.pack("<I", len(records)))
        for source, offset, length in records:
            data.extend(struct.pack("<III", source, offset, length))
        data.extend(struct.pack("<I", len(pool)))
        for target in pool:
            data.extend(struct.pack("<I", target))

    emit_decomposition(canonical_records, canonical_pool)
    emit_decomposition(compat_records, compat_pool)

    data.extend(struct.pack("<I", len(pairs)))
    for first, second, composite in pairs:
        data.extend(struct.pack("<III", first, second, composite))

    for form in FORMS:
        no_points = [cp for cp in codepoints()
                     if not unicodedata.is_normalized(form, chr(cp))]
        no_ranges = coalesce(no_points)
        use_maybe = maybe_ranges if form in ("NFC", "NFKC") else []
        data.extend(struct.pack("<I", len(no_ranges)))
        for start, end in no_ranges:
            data.extend(struct.pack("<II", start, end))
        data.extend(struct.pack("<I", len(use_maybe)))
        for start, end in use_maybe:
            data.extend(struct.pack("<II", start, end))
    return bytes(data)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true",
                        help="verify the committed table instead of writing it")
    args = parser.parse_args()

    root = Path(__file__).resolve().parents[2]
    output = root / "libs" / "std" / "unicode" / "normalize.bin"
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
