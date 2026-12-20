#!/usr/bin/env python3
"""Generate the std.unicode case-mapping table from Python's Unicode database.

The output is ``libs/std/unicode/case.bin`` (little-endian):
  - repeated table blocks:
      u32 count, then count fixed-size records
  - simple mapping tables (lower, upper, title, fold):
      records of (u32 source, u32 target), sorted by source; only changes stored
  - full mapping tables (lower, upper, title, fold):
      records of (u32 source, u8 length, u32 target[3]), sorted by source
  - cased ranges and case-ignorable ranges:
      records of (u32 start, u32 end), inclusive, coalesced

Unicode 15.0.0 data comes from Python 3.12's built-in Unicode database:
``str.upper/lower/title`` provide the full mappings (UnicodeData simple
mappings overridden by unconditional SpecialCasing entries) and
``str.casefold`` provides full case folding (statuses C and F). Locale-tailored
SpecialCasing entries (tr/az/lt) are excluded; the sole default contextual rule
(Final_Sigma) is applied at runtime by std.unicode.case.

Simple mappings follow the UnicodeData simple-mapping columns; the small
differences from deriving them out of the full mappings are pinned below from
Unicode 15.0.0 (UnicodeData.txt / CaseFolding.txt):
  - simple lower: U+0130 -> U+0069
  - simple upper: 27 Greek letters with ypogegrammeni -> +8 capital form
  - simple fold: the 28 CaseFolding status-S entries
Cased = Lowercase + Uppercase + Titlecase is derived from the single-character
predicates ``islower/isupper/istitle``; Case_Ignorable is category
Mn/Me/Cf/Lm/Sk plus the 17 Word_Break MidLetter/MidNumLet/Single_Quote
characters listed in ``CASE_IGNORABLE_EXTRA``.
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

SIMPLE_LOWER_EXCEPTIONS = {
    0x0130: 0x0069,
}

SIMPLE_UPPER_EXCEPTIONS = {
    0x1F80: 0x1F88, 0x1F81: 0x1F89, 0x1F82: 0x1F8A, 0x1F83: 0x1F8B,
    0x1F84: 0x1F8C, 0x1F85: 0x1F8D, 0x1F86: 0x1F8E, 0x1F87: 0x1F8F,
    0x1F90: 0x1F98, 0x1F91: 0x1F99, 0x1F92: 0x1F9A, 0x1F93: 0x1F9B,
    0x1F94: 0x1F9C, 0x1F95: 0x1F9D, 0x1F96: 0x1F9E, 0x1F97: 0x1F9F,
    0x1FA0: 0x1FA8, 0x1FA1: 0x1FA9, 0x1FA2: 0x1FAA, 0x1FA3: 0x1FAB,
    0x1FA4: 0x1FAC, 0x1FA5: 0x1FAD, 0x1FA6: 0x1FAE, 0x1FA7: 0x1FAF,
    0x1FB3: 0x1FBC, 0x1FC3: 0x1FCC, 0x1FF3: 0x1FFC,
}

SIMPLE_FOLD_EXCEPTIONS = {
    0x1E9E: 0x00DF,
    0x1F88: 0x1F80, 0x1F89: 0x1F81, 0x1F8A: 0x1F82, 0x1F8B: 0x1F83,
    0x1F8C: 0x1F84, 0x1F8D: 0x1F85, 0x1F8E: 0x1F86, 0x1F8F: 0x1F87,
    0x1F98: 0x1F90, 0x1F99: 0x1F91, 0x1F9A: 0x1F92, 0x1F9B: 0x1F93,
    0x1F9C: 0x1F94, 0x1F9D: 0x1F95, 0x1F9E: 0x1F96, 0x1F9F: 0x1F97,
    0x1FA8: 0x1FA0, 0x1FA9: 0x1FA1, 0x1FAA: 0x1FA2, 0x1FAB: 0x1FA3,
    0x1FAC: 0x1FA4, 0x1FAD: 0x1FA5, 0x1FAE: 0x1FA6, 0x1FAF: 0x1FA7,
    0x1FBC: 0x1FB3, 0x1FCC: 0x1FC3, 0x1FFC: 0x1FF3,
}

CASE_IGNORABLE_EXTRA = {
    0x0027,  # apostrophe
    0x002E,  # full stop
    0x003A,  # colon
    0x00B7,  # middle dot
    0x0387,  # Greek ano teleia
    0x055F,  # Armenian abbreviation mark
    0x05F4,  # Hebrew punctuation gershayim
    0x2018,  # left single quotation mark
    0x2019,  # right single quotation mark
    0x2024,  # one dot leader
    0x2027,  # hyphenation point
    0xFE13,  # presentation form for vertical colon
    0xFE52,  # small full stop
    0xFE55,  # small colon
    0xFF07,  # fullwidth apostrophe
    0xFF0E,  # fullwidth full stop
    0xFF1A,  # fullwidth colon
}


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


def simple_map(full_fn, exceptions):
    records = []
    for cp in codepoints():
        text = full_fn(chr(cp))
        if len(text) == 1:
            target = ord(text)
        else:
            target = exceptions.get(cp, cp)
        if target != cp:
            records.append((cp, target))
    return records


def full_map(full_fn):
    records = []
    for cp in codepoints():
        mapped = tuple(ord(ch) for ch in full_fn(chr(cp)))
        if mapped != (cp,):
            if len(mapped) > 3:
                raise SystemExit(f"mapping too long for U+{cp:04X}: {mapped}")
            records.append((cp, mapped))
    return records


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


def is_cased(ch: str) -> bool:
    return ch.islower() or ch.isupper() or ch.istitle()


def is_case_ignorable(cp: int) -> bool:
    return (unicodedata.category(chr(cp)) in ("Mn", "Me", "Cf", "Lm", "Sk")
            or cp in CASE_IGNORABLE_EXTRA)


def build_table() -> bytes:
    check_version()
    simple_lower = simple_map(str.lower, SIMPLE_LOWER_EXCEPTIONS)
    simple_upper = simple_map(str.upper, SIMPLE_UPPER_EXCEPTIONS)
    simple_title = simple_map(str.title, {})
    simple_fold = simple_map(str.casefold, SIMPLE_FOLD_EXCEPTIONS)
    full_lower = full_map(str.lower)
    full_upper = full_map(str.upper)
    full_title = full_map(str.title)
    full_fold = full_map(str.casefold)
    cased = coalesce(cp for cp in codepoints() if is_cased(chr(cp)))
    ignorable = coalesce(cp for cp in codepoints() if is_case_ignorable(cp))

    data = bytearray()

    def emit_pairs(records):
        data.extend(struct.pack("<I", len(records)))
        for source, target in records:
            data.extend(struct.pack("<II", source, target))

    def emit_full(records):
        data.extend(struct.pack("<I", len(records)))
        for source, targets in records:
            padded = list(targets) + [0] * (3 - len(targets))
            data.extend(struct.pack("<IBIII", source, len(targets), *padded))

    def emit_ranges(ranges):
        data.extend(struct.pack("<I", len(ranges)))
        for start, end in ranges:
            data.extend(struct.pack("<II", start, end))

    emit_pairs(simple_lower)
    emit_pairs(simple_upper)
    emit_pairs(simple_title)
    emit_pairs(simple_fold)
    emit_full(full_lower)
    emit_full(full_upper)
    emit_full(full_title)
    emit_full(full_fold)
    emit_ranges(cased)
    emit_ranges(ignorable)
    return bytes(data)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true",
                        help="verify the committed table instead of writing it")
    args = parser.parse_args()

    root = Path(__file__).resolve().parents[2]
    output = root / "libs" / "std" / "unicode" / "case.bin"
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
