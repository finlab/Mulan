#!/usr/bin/env python3
"""Generate the std.locale.collate table (CLDR 42 root + locale tailorings).

The output is ``libs/std/locale/collate.bin`` (little-endian):
  - Root collation table (CLDR 42 allkeys_CLDR, Unicode 15.0.0 weights):
      single block: u32 count, (u32 cp, u16 ce_offset, u8 ce_count) [7 bytes]
      multi block: u32 count, (u32 cp0, u32 cp1, u32 cp2, u8 key_len,
                               u16 ce_offset, u8 ce_count) [16 bytes]
      CE pool: u32 count, (u16 primary, u16 packed) [4 bytes]
        packed = secondary (bits 0..8) | tertiary (bits 9..13) | variable (14)
  - Implicit weight ranges (same Unicode 15.0.0 formulas as std.unicode.collate):
      Siniform: u32 count, (u32 start, u32 end, u32 base, u32 anchor)
      core Han: u32 count, (u32 start, u32 end)
      other Han: u32 count, (u32 start, u32 end)
  - Reorder groups: u32 count, (u32 start, u32 end) sorted by start.
  - Reorder remap tables: u32 count, each group_count * u32 new_base.
  - Tailored CE pool: u32 count, (u32 primary, u32 secondary, u32 tertiary,
    u32 flags) with scaled weights; flags bit 0 = variable.
  - Suppress-contraction pool: u32 count, u32 codepoints.
  - Locale table: u32 count, records [60 bytes]:
      u32 lang_code, u32 script_code, u32 remap_index (0 = none, else index+1),
      u32 suppress_offset, u32 suppress_count, u32 max_key_len,
      u32 block_offset, u32 length_counts[8] (key lengths 1..8)
  - Override record pool: u32 byte_length, then blocks per locale and per key
    length L: records (u32 key[L], u32 ce_offset, u32 ce_count)
    sorted by key tuple within each (locale, length) block.

Input is the pinned extract ``tools/localegen/cldr/collation-42.txt`` (CLDR 42
allkeys_CLDR entries, reorder groups, and default locale collation rules;
source SHA-256 checksums in its header).
"""

from __future__ import annotations

import argparse
import bisect
import hashlib
import re
import struct
import sys
import unicodedata
from fractions import Fraction
from pathlib import Path

EXPECTED_UNICODE_VERSION = "15.0.0"
EXPECTED_CLDR_VERSION = "42.0"
DATA_PATH = ("cldr", "collation-42.txt")
OUTPUT_PATH = ("libs", "std", "locale", "collate.bin")

WEIGHT_SCALE = 16384
MAX_OVERRIDE_KEY_LEN = 8
CORE_HAN_BLOCKS = [(0x4E00, 0x9FFF), (0xF900, 0xFAFF)]


class RuleParser:
    WHITESPACE = set(" \t\r\n\f\v")

    def __init__(self, text: str):
        text = text.replace("‎", "").replace("‏", "").replace("؜", "")
        lines = []
        for line in text.splitlines():
            out = []
            quoted = False
            i = 0
            while i < len(line):
                ch = line[i]
                if ch == "'":
                    if i + 1 < len(line) and line[i + 1] == "'":
                        out.append("''")
                        i += 2
                        continue
                    quoted = not quoted
                    out.append(ch)
                elif ch == "#" and not quoted:
                    break
                else:
                    out.append(ch)
                i += 1
            lines.append("".join(out))
        self.text = "\n".join(lines)
        self.pos = 0
        self.n = len(self.text)

    def skip_ws(self):
        while self.pos < self.n and self.text[self.pos] in self.WHITESPACE:
            self.pos += 1

    def parse_string(self):
        cps = []
        quoted = False
        while self.pos < self.n:
            ch = self.text[self.pos]
            if ch == "'":
                if self.pos + 1 < self.n and self.text[self.pos + 1] == "'":
                    cps.append(ord("'"))
                    self.pos += 2
                    continue
                quoted = not quoted
                self.pos += 1
                continue
            if ch == "\\":
                self.pos += 1
                if self.pos >= self.n:
                    raise SystemExit("dangling escape in collation rule")
                esc = self.text[self.pos]
                if esc == "u":
                    cps.append(int(self.text[self.pos + 1:self.pos + 5], 16))
                    self.pos += 5
                elif esc == "U":
                    cps.append(int(self.text[self.pos + 1:self.pos + 9], 16))
                    self.pos += 9
                elif esc == "t":
                    cps.append(9)
                    self.pos += 1
                elif esc == "n":
                    cps.append(10)
                    self.pos += 1
                elif esc == "r":
                    cps.append(13)
                    self.pos += 1
                elif esc == "\\":
                    cps.append(92)
                    self.pos += 1
                elif esc == "'":
                    cps.append(39)
                    self.pos += 1
                else:
                    cps.append(ord(esc))
                    self.pos += 1
                continue
            if not quoted and (ch in self.WHITESPACE or ch in "<>=&[/|"):
                break
            cps.append(ord(ch))
            self.pos += 1
        if quoted:
            raise SystemExit("unterminated quote in collation rule")
        return cps

    def parse_bracket(self):
        if self.text[self.pos] != "[":
            raise SystemExit("expected [")
        start = self.pos
        depth = 0
        while self.pos < self.n:
            ch = self.text[self.pos]
            if ch == "[":
                depth += 1
            elif ch == "]":
                depth -= 1
                if depth == 0:
                    self.pos += 1
                    return self.text[start + 1:self.pos - 1]
            self.pos += 1
        raise SystemExit("unterminated bracket in collation rule")

    def parse(self):
        items = []
        self.skip_ws()
        while self.pos < self.n:
            ch = self.text[self.pos]
            if ch == "[":
                items.append(("directive", self.parse_bracket()))
            elif ch == "&":
                self.pos += 1
                modifier = None
                if self.pos < self.n and self.text[self.pos] == "[":
                    modifier = self.parse_bracket()
                self.skip_ws()
                reset = self.parse_string()
                items.append(("reset", modifier, reset))
            elif ch == "<":
                count = 0
                while self.pos < self.n and self.text[self.pos] == "<":
                    count += 1
                    self.pos += 1
                star = False
                if self.pos < self.n and self.text[self.pos] == "*":
                    star = True
                    self.pos += 1
                self.skip_ws()
                rel = self.parse_string()
                ext = []
                if self.pos < self.n and self.text[self.pos] == "/":
                    self.pos += 1
                    ext = self.parse_string()
                items.append(("relation", count, star, rel, ext))
            elif ch == "=":
                self.pos += 1
                star = False
                if self.pos < self.n and self.text[self.pos] == "*":
                    star = True
                    self.pos += 1
                self.skip_ws()
                rel = self.parse_string()
                ext = []
                if self.pos < self.n and self.text[self.pos] == "/":
                    self.pos += 1
                    ext = self.parse_string()
                items.append(("relation", 5, star, rel, ext))
            elif ch == "|":
                raise SystemExit("collation context syntax unsupported")
            else:
                raise SystemExit(
                    f"unexpected rule character {ch!r} at {self.pos}: "
                    f"{self.text[self.pos:self.pos + 40]!r}"
                )
            self.skip_ws()
        return items


def nfd_cps(cps):
    text = "".join(chr(c) for c in cps)
    norm = unicodedata.normalize("NFD", text)
    return tuple(ord(ch) for ch in norm)


def expand_ranges(cps):
    out = []
    i = 0
    while i < len(cps):
        if i + 2 < len(cps) and cps[i + 1] == ord("-"):
            for cp in range(cps[i], cps[i + 2] + 1):
                out.append(cp)
            i += 3
        else:
            out.append(cps[i])
            i += 1
    return out


def expand_star(cps):
    for cp in expand_ranges(cps):
        yield (cp,)


def ce_strength(ce):
    p, s, t, _var = ce
    if p != 0:
        return 1
    if s != 0:
        return 2
    if t != 0:
        return 3
    return 4


class Compiler:
    def __init__(self, root_single, root_multi, pvals, svals, tvals,
                 groups, locale_rules):
        self.root_single = root_single
        self.root_multi = root_multi
        self.pvals = pvals
        self.svals = svals
        self.tvals = tvals
        self.groups = groups
        self.locale_rules = locale_rules
        self.overrides = {}
        self.suppressed = set()
        self.case_first = None
        self.remap = None
        self.remap_ranges = None
        self.p_set = []
        self.s_set = []
        self.t_set = []

    def set_reorder(self, requested):
        groups = self.groups
        tokens = [g[2] for g in groups]
        core = ["SPACE", "SYMBOL", "DIGIT"]
        req = []
        for tok in requested:
            if tok == "others":
                continue
            if tok in tokens and tok not in req:
                req.append(tok)
        if "others" in requested:
            final = []
            for tok in requested:
                if tok == "others":
                    for t in tokens:
                        if t not in core and t not in req and t not in final:
                            final.append(t)
                elif tok in tokens and tok not in final:
                    final.append(tok)
            final_tokens = [t for t in core if t in tokens and t not in final] + final
        else:
            final_tokens = [t for t in core if t in tokens]
            for tok in req:
                if tok not in final_tokens:
                    final_tokens.append(tok)
            for tok in tokens:
                if tok not in final_tokens:
                    final_tokens.append(tok)
        by_tok = {g[2]: g for g in groups}
        new_base = {}
        offset = 0
        for tok in final_tokens:
            if tok not in by_tok:
                continue
            g = by_tok[tok]
            new_base[tok] = offset
            offset += g[1] - g[0] + 1
        if offset != 0x10000:
            raise SystemExit(f"reorder width mismatch: {offset}")
        remap_ranges = []
        remap = []
        for old_start, old_end, tok in groups:
            nb = new_base.get(tok, old_start)
            remap_ranges.append((old_start, old_end, nb))
            remap.append(nb)
        self.remap_ranges = remap_ranges
        self.remap = tuple(remap)
        self.init_weight_sets()

    def transform_p(self, p):
        if p == 0 or self.remap_ranges is None:
            return p
        lo, hi = 0, len(self.remap_ranges)
        while lo + 1 < hi:
            mid = (lo + hi) // 2
            if self.remap_ranges[mid][0] <= p:
                lo = mid
            else:
                hi = mid
        a, b, nb = self.remap_ranges[lo]
        if not (a <= p <= b):
            raise SystemExit(f"primary {p:#x} outside group ranges")
        return nb + (p - a)

    def get_base_single(self, cp):
        ces = self.root_single.get(cp)
        if ces is None:
            ces = implicit_ces(cp, self.siniform, self.core_han, self.other_han)
        out = []
        for p, s, t, var in ces:
            out.append((Fraction(self.transform_p(p)) if p else Fraction(0),
                        Fraction(s), Fraction(t), var))
        return tuple(out)

    def get_base_multi(self, key):
        ces = self.root_multi.get(key)
        if ces is None:
            return None
        out = []
        for p, s, t, var in ces:
            out.append((Fraction(self.transform_p(p)) if p else Fraction(0),
                        Fraction(s), Fraction(t), var))
        return tuple(out)

    def lookup(self, cps):
        cps = tuple(cps)
        result = []
        i = 0
        n = len(cps)
        max_ov = max((len(k) for k in self.overrides), default=0)
        while i < n:
            best = None
            best_len = 0
            maxl = min(max_ov, n - i)
            for length in range(maxl, 0, -1):
                key = cps[i:i + length]
                if key in self.overrides:
                    best = self.overrides[key]
                    best_len = length
                    break
            for length in range(min(3, n - i), 0, -1):
                key = cps[i:i + length]
                if length == 1:
                    if key[0] in self.root_single:
                        if length > best_len or best is None:
                            best = self.get_base_single(key[0])
                            best_len = length
                        break
                else:
                    bces = self.get_base_multi(key)
                    if bces is not None:
                        if length > best_len or best is None:
                            best = bces
                            best_len = length
                        break
            if best is None:
                best = self.get_base_single(cps[i])
                best_len = 1
            result.extend(best)
            i += best_len
        return result

    def init_weight_sets(self):
        ps = {Fraction(self.transform_p(p)) for p in self.pvals}
        for p in [0xFB00, 0xFB01, 0xFB02, 0xFB40, 0xFB41, 0xFB80, 0xFB81,
                  0xFB82, 0xFB83, 0xFB84, 0xFB85, 0xFB86, 0xFBC0, 0xFBE1,
                  0xFFFD, 0xFFFE]:
            ps.add(Fraction(self.transform_p(p)))
        self.p_set = sorted(ps)
        self.s_set = sorted({Fraction(0)} | {Fraction(s) for s in self.svals})
        self.t_set = sorted({Fraction(0)} | {Fraction(t) for t in self.tvals})

    def insert_after(self, level, current):
        arr = [None, self.p_set, self.s_set, self.t_set][level]
        idx = bisect.bisect_right(arr, current)
        if idx < len(arr):
            nxt = arr[idx]
            new = (current + nxt) / 2
        else:
            new = current + 1
        bisect.insort(arr, new)
        return new

    def insert_before(self, level, current):
        arr = [None, self.p_set, self.s_set, self.t_set][level]
        idx = bisect.bisect_left(arr, current)
        if idx > 0:
            prev = arr[idx - 1]
            new = (prev + current) / 2
        else:
            if current <= 0:
                raise SystemExit("cannot insert before minimum weight")
            new = current / 2
        bisect.insort(arr, new)
        return new

    def apply_relation(self, op, cps, ext, before_strength, current):
        cps = nfd_cps(cps)
        ext_cps = nfd_cps(ext) if ext else ()
        current = list(current)
        if op == 5:
            new_ces = list(current)
        else:
            k = op
            idx = -1
            for j in range(len(current) - 1, -1, -1):
                if ce_strength(current[j]) <= k:
                    idx = j
                    break
            if idx < 0:
                current = [(Fraction(0), Fraction(0), Fraction(0), False)]
                idx = 0
            p, s, t, var = current[idx]
            ce_list = current[:idx]
            if before_strength and before_strength == k:
                if k == 1:
                    p = self.insert_before(1, p)
                    s, t = Fraction(32), Fraction(2)
                elif k == 2:
                    s = self.insert_before(2, s)
                    t = Fraction(2)
                else:
                    t = self.insert_before(3, t)
            else:
                if k == 1:
                    p = self.insert_after(1, p)
                    s, t = Fraction(32), Fraction(2)
                elif k == 2:
                    s = self.insert_after(2, s)
                    t = Fraction(2)
                elif k == 3:
                    t = self.insert_after(3, t)
                else:
                    raise SystemExit("quaternary relation unsupported")
            ce_list.append((p, s, t, var))
            new_ces = ce_list
        ext_ces = self.lookup(ext_cps) if ext_cps else []
        if ext_ces:
            self.overrides[cps] = tuple(new_ces + ext_ces)
        else:
            self.overrides[cps] = tuple(new_ces)
        return new_ces, ext_ces

    def load_rules(self, locale, ctype):
        if ctype == "search":
            return ""
        key = locale
        if key not in self.locale_rules:
            # normalize case/underscore
            alt = key.replace("_", "-")
            for candidate, val in self.locale_rules.items():
                if candidate.lower() == alt.lower():
                    return val
            raise SystemExit(f"unknown import locale {locale!r}")
        return self.locale_rules[key]

    def run_import(self, target, depth):
        if depth > 10:
            raise SystemExit("import recursion")
        parts = target.split("-u-co-")
        locale = parts[0]
        ctype = parts[1] if len(parts) > 1 else None
        text = self.load_rules(locale, ctype)
        if text:
            self.run_rules(text, depth)

    def run_rules(self, text, depth=0):
        if depth > 10:
            raise SystemExit("import recursion")
        items = RuleParser(text).parse()
        current_ces = None
        before_strength = 0
        for item in items:
            kind = item[0]
            if kind == "directive":
                content = item[1].strip()
                if content.startswith("reorder "):
                    self.set_reorder(content.split()[1:])
                elif content.startswith("import "):
                    self.run_import(content.split()[1], depth + 1)
                elif content.startswith("suppressContractions"):
                    inner = content[len("suppressContractions"):].strip()
                    if inner.startswith("[") and inner.endswith("]"):
                        inner = inner[1:-1]
                    cps = RuleParser(inner).parse_string() if inner else []
                    self.suppressed.update(expand_ranges(cps))
                elif content.startswith("caseFirst"):
                    self.case_first = content.split()[1]
                elif content.startswith(("normalization", "alternate", "strength",
                                         "optimize")):
                    pass
                else:
                    raise SystemExit(f"unsupported collation directive: {content!r}")
            elif kind == "reset":
                _, modifier, reset = item
                before_strength = 0
                if modifier is not None:
                    m = modifier.strip()
                    if m.startswith("before "):
                        before_strength = int(m.split()[1])
                    else:
                        low = m.lower()
                        if low in ("last tertiary ignorable",
                                   "last secondary ignorable"):
                            # Secondary-ignorable CEs (p=s=0, t!=0) sort after
                            # all ordinary tertiary weights (WF2).
                            const_t = Fraction(max(self.tvals) + 1)
                            current_ces = [(Fraction(0), Fraction(0),
                                            const_t, False)]
                            continue
                        raise SystemExit(f"unsupported reset position {m!r}")
                current_ces = self.lookup(nfd_cps(reset))
            elif kind == "relation":
                _, op, star, rel, ext = item
                if current_ces is None:
                    raise SystemExit("relation without reset")
                if star:
                    for one in expand_star(rel):
                        current_ces, _ = self.apply_relation(
                            op, one, ext, before_strength, current_ces)
                        before_strength = 0
                        ext = []
                else:
                    current_ces, _ = self.apply_relation(
                        op, rel, ext, before_strength, current_ces)
                    before_strength = 0
            else:
                raise SystemExit(f"unexpected item {kind!r}")


def implicit_ces(cp, siniform, core_han, other_han):
    def in_pairs(ranges, value):
        lo, hi = 0, len(ranges)
        while lo < hi:
            mid = (lo + hi) // 2
            start, end = ranges[mid]
            if value < start:
                hi = mid
            elif value > end:
                lo = mid + 1
            else:
                return True
        return False

    for start, end, base, anchor in siniform:
        if start <= cp <= end:
            return ((base, 0x20, 2, False),
                    ((cp - anchor) | 0x8000, 0, 0, False))
    if in_pairs(core_han, cp):
        return ((0xFB40 + (cp >> 15), 0x20, 2, False),
                (((cp & 0x7FFF) | 0x8000), 0, 0, False))
    if in_pairs(other_han, cp):
        return ((0xFB80 + (cp >> 15), 0x20, 2, False),
                (((cp & 0x7FFF) | 0x8000), 0, 0, False))
    return ((0xFBC0 + (cp >> 15), 0x20, 2, False),
            (((cp & 0x7FFF) | 0x8000), 0, 0, False))


def contiguous_assigned(start, end):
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


def load_extract(path: Path):
    version = None
    cldr_version = None
    groups = []
    directives = []
    ui_ranges = []
    root_single = {}
    root_multi = {}
    locales = {}
    pvals = set()
    svals = set()
    tvals = set()
    mode = None
    current_key = None
    current_lines = []

    def add_root(key, rest):
        ces = []
        for alt, p, sec, ter in re.findall(
                r"\[([.*])([0-9A-Fa-f]+)\.([0-9A-Fa-f]+)\.([0-9A-Fa-f]+)\]",
                rest):
            p, sec, ter = int(p, 16), int(sec, 16), int(ter, 16)
            if p > 0xFFFF or sec > 0x1FF or ter > 0x1F:
                raise SystemExit(f"root weight out of range in {key}")
            if alt == "*" and p == 0:
                raise SystemExit(f"variable CE with zero primary in {key}")
            ces.append((p, sec, ter, alt == "*"))
            if p:
                pvals.add(p)
            if sec:
                svals.add(sec)
            if ter:
                tvals.add(ter)
        if len(key) == 1:
            if key[0] in root_single:
                raise SystemExit(f"duplicate root key {key}")
            root_single[key[0]] = tuple(ces)
        else:
            if len(key) > 3:
                raise SystemExit(f"root key too long: {key}")
            if key in root_multi:
                raise SystemExit(f"duplicate root key {key}")
            root_multi[key] = tuple(ces)

    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.rstrip()
        if line.startswith("# unicode-version:"):
            version = line.split(":", 1)[1].strip()
            continue
        if line.startswith("# cldr-version:"):
            cldr_version = line.split(":", 1)[1].strip()
            continue
        if line.startswith("#") or not line.strip():
            continue
        if mode == "locale":
            if line == "ENDLOCALE":
                locales[current_key] = "\n".join(current_lines)
                mode = None
                current_lines = []
            else:
                current_lines.append(raw)
            continue
        if line.startswith("LOCALE "):
            fields = line.split()
            current_key = fields[1]
            current_lines = []
            mode = "locale"
            continue
        if line.startswith("GROUP "):
            fields = line.split()
            groups.append((int(fields[1], 16), int(fields[2], 16), fields[3]))
            continue
        if line.startswith("@implicitweights"):
            body = line[len("@implicitweights"):].strip()
            span, base_text = [part.strip() for part in body.split(";", 1)]
            lo, hi = span.split("..")
            directives.append((int(lo, 16), int(hi, 16), int(base_text, 16)))
            continue
        if line.startswith("UI "):
            fields = line.split()
            ui_ranges.append((int(fields[1], 16), int(fields[2], 16)))
            continue
        if line.startswith("ROOT "):
            body = line[len("ROOT "):]
            key_text, ce_text = body.split(";", 1)
            key = tuple(int(x, 16) for x in key_text.split())
            add_root(key, ce_text)
            continue
        raise SystemExit(f"unknown extract line: {line[:80]!r}")
    if version != EXPECTED_UNICODE_VERSION:
        raise SystemExit(f"extract Unicode version {version} != {EXPECTED_UNICODE_VERSION}")
    if cldr_version != EXPECTED_CLDR_VERSION:
        raise SystemExit(f"extract CLDR version {cldr_version} != {EXPECTED_CLDR_VERSION}")
    if unicodedata.unidata_version != EXPECTED_UNICODE_VERSION:
        raise SystemExit(
            f"Python unicodedata {unicodedata.unidata_version} != {EXPECTED_UNICODE_VERSION}"
        )
    # Siniform implicit ranges (assigned code points only).
    base_anchor = {}
    for start, _end, base in directives:
        if base not in base_anchor or start < base_anchor[base]:
            base_anchor[base] = start
    siniform = []
    for start, end, base in directives:
        anchor = base_anchor[base]
        if start < anchor or end - anchor > 0x7FFF:
            raise SystemExit("siniform range out of anchor span")
        for r_start, r_end in contiguous_assigned(start, end):
            if r_end - anchor > 0x7FFF:
                raise SystemExit("siniform range out of anchor span")
            siniform.append((r_start, r_end, base, anchor))
    siniform.sort(key=lambda record: record[0])
    core_han = intersect_ranges(ui_ranges, CORE_HAN_BLOCKS)
    other_han = subtract_ranges(ui_ranges, core_han)
    return (root_single, root_multi, sorted(pvals), sorted(svals), sorted(tvals),
            groups, locales, siniform, core_han, other_han)


def encode_code(text, width):
    data = text.encode("ascii")
    if len(data) > width:
        raise SystemExit(f"code too long: {text!r}")
    value = 0
    for index, byte in enumerate(data):
        value |= byte << (8 * index)
    return value


def build_table(extract_path: Path) -> bytes:
    (root_single, root_multi, pvals, svals, tvals, groups, locales,
     siniform, core_han, other_han) = load_extract(extract_path)

    # Compile every locale present in the extract.
    compiled = []
    for locale in sorted(locales):
        lang = locale.split("-")[0]
        script = ""
        for part in locale.split("-")[1:]:
            if len(part) == 4 and part.isalpha():
                script = part.capitalize()
        compiler = Compiler(root_single, root_multi, pvals, svals, tvals,
                            groups, locales)
        compiler.siniform = siniform
        compiler.core_han = core_han
        compiler.other_han = other_han
        compiler.init_weight_sets()
        text = locales[locale]
        if locale in ("nb", "nn") and not text.strip():
            text = locales.get("no", "")
        if text:
            compiler.run_rules(text)
        if compiler.case_first not in (None, "off"):
            if compiler.case_first != "upper":
                raise SystemExit(f"unsupported caseFirst {compiler.case_first!r}")
            raise SystemExit(f"caseFirst upper unsupported for {locale}")
        for key, ces in compiler.overrides.items():
            if len(ces) > 24 * len(key):
                raise SystemExit(f"override expansion exceeds bound in {locale}: {key}")
        compiled.append((locale, lang, script, compiler))
    for key, ces in root_single.items():
        if len(ces) > 24:
            raise SystemExit(f"root expansion exceeds bound: {key}")

    # Root table.
    single_records = []
    multi_records = []
    root_ce_pool = []
    for cp in sorted(root_single):
        ces = root_single[cp]
        if len(root_ce_pool) > 0xFFFF or len(ces) > 0xFF:
            raise SystemExit("root single entry overflow")
        offset = len(root_ce_pool)
        for p, sec, ter, var in ces:
            packed = sec | (ter << 9) | ((1 if var else 0) << 14)
            root_ce_pool.append((p, packed))
        single_records.append((cp, offset, len(ces)))
    for key in sorted(root_multi):
        ces = root_multi[key]
        if len(root_ce_pool) > 0xFFFF or len(ces) > 0xFF:
            raise SystemExit("root contraction entry overflow")
        offset = len(root_ce_pool)
        for p, sec, ter, var in ces:
            packed = sec | (ter << 9) | ((1 if var else 0) << 14)
            root_ce_pool.append((p, packed))
        padded = list(key) + [0] * (3 - len(key))
        multi_records.append((padded[0], padded[1], padded[2], len(key),
                              offset, len(ces)))

    # Tailored CE pool, suppress pool, reorder remaps, override records.
    tailored_pool = []
    suppress_pool = []
    remap_tables = []
    remap_dedup = {}
    locale_records = []
    override_pool = bytearray()

    for locale, lang, script, compiler in compiled:
        if (not compiler.overrides and compiler.remap is None and
                not compiler.suppressed):
            continue
        # Assign scaled integer weights, preserving rational ordering.
        non_integer = [[], [], []]
        for ces in compiler.overrides.values():
            for p, s, t, _var in ces:
                for level, value in enumerate((p, s, t)):
                    if value.denominator != 1:
                        non_integer[level].append(value)
        rank_map = [{}, {}, {}]
        for level in range(3):
            for value in sorted(set(non_integer[level])):
                floor = value.numerator // value.denominator
                table = rank_map[level].setdefault(floor, {})
                rank = len(table) + 1
                table[value] = rank
                if rank >= WEIGHT_SCALE:
                    raise SystemExit(f"weight slot overflow in {locale}")

        def map_weight(level, value):
            if value.denominator == 1:
                scaled = int(value) * WEIGHT_SCALE
            else:
                floor = value.numerator // value.denominator
                scaled = floor * WEIGHT_SCALE + rank_map[level][floor][value]
            if scaled < 0 or scaled > 0x7FFFFFFF:
                raise SystemExit(f"scaled weight out of range in {locale}")
            return scaled

        remap_index = 0
        if compiler.remap is not None:
            if len(compiler.remap) != len(groups):
                raise SystemExit(f"remap width mismatch in {locale}")
            if compiler.remap not in remap_dedup:
                remap_dedup[compiler.remap] = len(remap_tables)
                remap_tables.append(compiler.remap)
            remap_index = remap_dedup[compiler.remap] + 1

        suppress_offset = len(suppress_pool)
        suppressed = sorted(compiler.suppressed)
        suppress_pool.extend(suppressed)

        by_length = {length: [] for length in range(1, MAX_OVERRIDE_KEY_LEN + 1)}
        max_key_len = 0
        for key in sorted(compiler.overrides):
            length = len(key)
            if length > MAX_OVERRIDE_KEY_LEN:
                raise SystemExit(f"override key too long in {locale}: {key}")
            max_key_len = max(max_key_len, length)
            ces = compiler.overrides[key]
            offset = len(tailored_pool)
            for p, s, t, var in ces:
                tailored_pool.append((map_weight(0, p), map_weight(1, s),
                                      map_weight(2, t), 1 if var else 0))
            by_length[length].append((key, offset, len(ces)))

        block_offset = len(override_pool)
        length_counts = []
        for length in range(1, MAX_OVERRIDE_KEY_LEN + 1):
            records = sorted(by_length[length], key=lambda item: item[0])
            length_counts.append(len(records))
            for key, offset, count in records:
                for cp in key:
                    override_pool.extend(struct.pack("<I", cp))
                override_pool.extend(struct.pack("<II", offset, count))

        locale_records.append((
            encode_code(lang, 3), encode_code(script, 4), remap_index,
            suppress_offset, len(suppressed), max_key_len, block_offset,
            tuple(length_counts)))

    locale_records.sort(key=lambda record: (record[0], record[1]))
    for index in range(1, len(locale_records)):
        if locale_records[index][:2] == locale_records[index - 1][:2]:
            raise SystemExit("duplicate locale record")

    data = bytearray()
    # Root table.
    data.extend(struct.pack("<I", len(single_records)))
    for cp, offset, count in single_records:
        data.extend(struct.pack("<IHB", cp, offset, count))
    data.extend(struct.pack("<I", len(multi_records)))
    for cp0, cp1, cp2, key_len, offset, count in multi_records:
        data.extend(struct.pack("<IIIBHB", cp0, cp1, cp2, key_len,
                                offset, count))
    data.extend(struct.pack("<I", len(root_ce_pool)))
    for p, packed in root_ce_pool:
        data.extend(struct.pack("<HH", p, packed))
    # Implicit ranges.
    data.extend(struct.pack("<I", len(siniform)))
    for start, end, base, anchor in siniform:
        data.extend(struct.pack("<IIII", start, end, base, anchor))
    data.extend(struct.pack("<I", len(core_han)))
    for start, end in core_han:
        data.extend(struct.pack("<II", start, end))
    data.extend(struct.pack("<I", len(other_han)))
    for start, end in other_han:
        data.extend(struct.pack("<II", start, end))
    # Reorder groups.
    data.extend(struct.pack("<I", len(groups)))
    for start, end, _token in groups:
        data.extend(struct.pack("<II", start, end))
    # Reorder remap tables.
    data.extend(struct.pack("<I", len(remap_tables)))
    for remap in remap_tables:
        for value in remap:
            data.extend(struct.pack("<I", value))
    # Tailored CE pool.
    data.extend(struct.pack("<I", len(tailored_pool)))
    for p, s, t, flags in tailored_pool:
        data.extend(struct.pack("<IIII", p, s, t, flags))
    # Suppress-contraction codepoints.
    data.extend(struct.pack("<I", len(suppress_pool)))
    for cp in suppress_pool:
        data.extend(struct.pack("<I", cp))
    # Locale table.
    data.extend(struct.pack("<I", len(locale_records)))
    for record in locale_records:
        lang_code, script_code, remap_index, suppress_offset, suppress_count, \
            max_key_len, block_offset, length_counts = record
        values = (lang_code, script_code, remap_index, suppress_offset,
                  suppress_count, max_key_len, block_offset) + length_counts
        data.extend(struct.pack("<15I", *values))
    # Override record pool.
    data.extend(struct.pack("<I", len(override_pool)))
    data.extend(override_pool)
    return bytes(data)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true",
                        help="verify the committed table instead of writing it")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[2]
    data_path = Path(__file__).resolve().parent.joinpath(*DATA_PATH)
    output = root.joinpath(*OUTPUT_PATH)
    data = build_table(data_path)
    digest = hashlib.sha256(data).hexdigest()
    print(f"CLDR {EXPECTED_CLDR_VERSION} / Unicode {EXPECTED_UNICODE_VERSION}: "
          f"{len(data)} bytes, sha256 {digest}")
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
