#!/usr/bin/env python3
"""Probe the platform C ABI and emit cstd.defs plus the stdint typedefs.

Hand-written platform arms drift silently (wchar_t/wint_t/clock_t/fpos_t/jmp_buf
differ per OS and per libc).  This generator compiles one probe with the target
compiler and records sizes, alignments, signedness, and struct offsets, so the
same script can produce macOS/ARM64 output on the target machine or in CI.
"""

from __future__ import annotations

import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent

PROBE = r"""
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <wchar.h>
#include <wctype.h>
#include <fenv.h>
#include <setjmp.h>
#include <signal.h>
#include <locale.h>
#include <inttypes.h>

#define P(t) printf("T %s %zu %zu %d\n", #t, sizeof(t), __alignof__(t), ((t)-1 < (t)0))
#define A(t) printf("A %s %zu %zu\n", #t, sizeof(t), __alignof__(t))
#define O(s, f) printf("O %s %s %zu\n", #s, #f, offsetof(struct s, f))
#define D(t) printf("D %s %zu %zu\n", #t, sizeof(t), __alignof__(t))
#define F(t, f) printf("F %s %s %zu\n", #t, #f, sizeof(((t*)0)->f))

int main(void) {
  P(size_t); P(ptrdiff_t);
  P(wchar_t); P(wint_t); P(clock_t); P(time_t); P(sig_atomic_t);
  P(int_least8_t); P(int_least16_t); P(int_least32_t); P(int_least64_t);
  P(int_fast8_t); P(int_fast16_t); P(int_fast32_t); P(int_fast64_t);
  P(intmax_t); P(intptr_t);
  P(uint_least8_t); P(uint_least16_t); P(uint_least32_t); P(uint_least64_t);
  P(uint_fast8_t); P(uint_fast16_t); P(uint_fast32_t); P(uint_fast64_t);
  P(uintmax_t); P(uintptr_t);

  A(fpos_t); A(mbstate_t); A(fenv_t); A(fexcept_t); A(jmp_buf);
  A(wctype_t); A(wctrans_t);

  printf("S tm %zu %zu\n", sizeof(struct tm), __alignof__(struct tm));
  O(tm, tm_sec); O(tm, tm_min); O(tm, tm_hour); O(tm, tm_mday); O(tm, tm_mon);
  O(tm, tm_year); O(tm, tm_wday); O(tm, tm_yday); O(tm, tm_isdst);

  printf("S lconv %zu %zu\n", sizeof(struct lconv), __alignof__(struct lconv));
  O(lconv, decimal_point); O(lconv, thousands_sep); O(lconv, grouping);
  O(lconv, int_curr_symbol); O(lconv, currency_symbol); O(lconv, mon_decimal_point);
  O(lconv, mon_thousands_sep); O(lconv, mon_grouping); O(lconv, positive_sign);
  O(lconv, negative_sign); O(lconv, int_frac_digits); O(lconv, frac_digits);
  O(lconv, p_cs_precedes); O(lconv, p_sep_by_space); O(lconv, n_cs_precedes);
  O(lconv, n_sep_by_space); O(lconv, p_sign_posn); O(lconv, n_sign_posn);

  D(div_t); F(div_t, quot); F(div_t, rem);
  D(ldiv_t); F(ldiv_t, quot); F(ldiv_t, rem);
  D(lldiv_t); F(lldiv_t, quot); F(lldiv_t, rem);
  D(imaxdiv_t); F(imaxdiv_t, quot); F(imaxdiv_t, rem);
  return 0;
}
"""


def scalar(size: int, signed: bool) -> str:
    table = {
        (1, True): "char",
        (1, False): "byte",
        (2, True): "short",
        (2, False): "ushort",
        (4, True): "int",
        (4, False): "uint",
        (8, True): "long",
        (8, False): "ulong",
    }
    return table[(size, signed)]


def run_probe(gcc: str) -> dict:
    with tempfile.TemporaryDirectory() as temp:
        source = Path(temp) / "probe.c"
        exe = Path(temp) / "probe.exe"
        source.write_text(PROBE, encoding="utf-8", newline="\n")
        built = subprocess.run([gcc, "-std=c11", str(source), "-o", str(exe)],
                               capture_output=True, text=True)
        if built.returncode != 0:
            raise SystemExit("probe compile failed:\n%s\n%s" % (built.stdout, built.stderr))
        ran = subprocess.run([str(exe)], capture_output=True, text=True)
        if ran.returncode != 0:
            raise SystemExit("probe run failed")
        data = {"types": {}, "aggregates": {}, "sizes": {}, "offsets": {}, "fields": {}}
        for line in ran.stdout.splitlines():
            parts = line.split()
            if not parts:
                continue
            if parts[0] == "T":
                data["types"][parts[1]] = (int(parts[2]), int(parts[3]), parts[4] == "1")
            elif parts[0] == "A":
                data["aggregates"][parts[1]] = (int(parts[2]), int(parts[3]))
            elif parts[0] == "S":
                data["sizes"][parts[1]] = (int(parts[2]), int(parts[3]))
            elif parts[0] == "O":
                data["offsets"][(parts[1], parts[2])] = int(parts[3])
            elif parts[0] == "D":
                data["sizes"][parts[1]] = (int(parts[2]), int(parts[3]))
            elif parts[0] == "F":
                data["fields"][(parts[1], parts[2])] = int(parts[3])
        return data


def emit_defs(data: dict) -> str:
    lines = ["public unit;", "", "use std.comptime;", ""]
    types = data["types"]

    def alias(name: str, size: int, signed: bool) -> None:
        lines.append("public type %s = %s;" % (name, scalar(size, signed)))

    size, _, size_signed = types["size_t"]
    lines.append("public type size_t = %s;" % ("usize" if size == 8 and not size_signed
                                                else scalar(size, size_signed)))
    ptrdiff, _, ptrdiff_signed = types["ptrdiff_t"]
    lines.append("public type ptrdiff_t = %s;" % ("isize" if ptrdiff == 8 and ptrdiff_signed
                                                  else scalar(ptrdiff, ptrdiff_signed)))
    lines.append("public type ssize_t = isize;")
    for name in ("wchar_t", "wint_t", "clock_t", "time_t", "sig_atomic_t"):
        size, _, signed = types[name]
        alias(name, size, signed)

    # wctype_t/wctrans_t are handles; their C signedness is not meaningful.
    for name in ("wctype_t", "wctrans_t"):
        size, _ = data["aggregates"][name]
        lines.append("public type %s = %s;" % (name, scalar(size, False)))

    for name in ("fpos_t", "mbstate_t", "fenv_t", "fexcept_t", "jmp_buf"):
        size, align = data["aggregates"][name]
        lines.append("public align(%d) struct %s { public byte[%d] data; }" % (align, name, size))

    lines.append("public struct FILE { public byte opaque; }")
    lines.append("")

    tm_size, tm_align = data["sizes"]["tm"]
    tm_fields = ["tm_sec", "tm_min", "tm_hour", "tm_mday", "tm_mon", "tm_year",
                 "tm_wday", "tm_yday", "tm_isdst"]
    lines.append("public align(%d) struct tm {" % tm_align)
    cursor = 0
    for index, field in enumerate(tm_fields):
        offset = data["offsets"][("tm", field)]
        if offset > cursor:
            lines.append("    private byte[%d] _pad%d;" % (offset - cursor, index))
        lines.append("    public int %s;" % field)
        cursor = offset + 4
    if tm_size > cursor:
        lines.append("    private byte[%d] _reserved;" % (tm_size - cursor))
    lines.append("}")
    lines.append("")

    lconv_size, lconv_align = data["sizes"]["lconv"]
    pointer_fields = ["decimal_point", "thousands_sep", "grouping", "int_curr_symbol",
                      "currency_symbol", "mon_decimal_point", "mon_thousands_sep",
                      "mon_grouping", "positive_sign", "negative_sign"]
    char_fields = ["int_frac_digits", "frac_digits", "p_cs_precedes", "p_sep_by_space",
                   "n_cs_precedes", "n_sep_by_space", "p_sign_posn", "n_sign_posn"]
    lines.append("public align(%d) struct lconv {" % lconv_align)
    cursor = 0
    field_index = 0
    for field in pointer_fields + char_fields:
        offset = data["offsets"][("lconv", field)]
        if offset > cursor:
            lines.append("    private byte[%d] _pad%d;" % (offset - cursor, field_index))
        if field in pointer_fields:
            lines.append("    public char* %s;" % field)
            cursor = offset + 8
        else:
            lines.append("    public char %s;" % field)
            cursor = offset + 1
        field_index += 1
    if lconv_size > cursor:
        lines.append("    private byte[%d] _reserved;" % (lconv_size - cursor))
    lines.append("}")
    lines.append("")

    for name in ("div_t", "ldiv_t", "lldiv_t", "imaxdiv_t"):
        size, _ = data["sizes"][name]
        field_size = data["fields"][(name, "quot")]
        signed = True
        lines.append("public struct %s {" % name)
        lines.append("    public %s quot;" % scalar(field_size, signed))
        lines.append("    public %s rem;" % scalar(field_size, signed))
        lines.append("}")
        if size != field_size * 2:
            lines.append("// warning: %s size %d differs from two fields" % (name, size))
    lines.append("")
    lines.append("public type signal_handler = unsafe (int) => void;")
    lines.append("")
    return "\n".join(lines)


def emit_stdint(data: dict) -> str:
    types = data["types"]
    lines = []
    pairs = [
        ("int8_t", "int_least8_t", "int_fast8_t", "intmax_t", "intptr_t"),
        ("uint8_t", "uint_least8_t", "uint_fast8_t", "uintmax_t", "uintptr_t"),
    ]
    # C99 fixed-width names are not probed; derive them from the least types.
    fixed = {
        "int8_t": 8, "uint8_t": 8, "int16_t": 16, "uint16_t": 16,
        "int32_t": 32, "uint32_t": 32, "int64_t": 64, "uint64_t": 64,
    }
    for name, bits in fixed.items():
        size = bits // 8
        signed = not name.startswith("u")
        lines.append("public type %s = %s;" % (name, scalar(size, signed)))
    for name in ("int_least8_t", "int_least16_t", "int_least32_t", "int_least64_t",
                 "int_fast8_t", "int_fast16_t", "int_fast32_t", "int_fast64_t",
                 "intmax_t", "intptr_t"):
        size, _, signed = types[name]
        lines.append("public type %s = %s;" % (name, scalar(size, signed)))
    for name in ("uint_least8_t", "uint_least16_t", "uint_least32_t", "uint_least64_t",
                 "uint_fast8_t", "uint_fast16_t", "uint_fast32_t", "uint_fast64_t",
                 "uintmax_t", "uintptr_t"):
        size, _, signed = types[name]
        lines.append("public type %s = %s;" % (name, scalar(size, signed)))
    lines.append("")
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--gcc", default="gcc")
    parser.add_argument("--out-defs", required=True)
    parser.add_argument("--out-stdint", required=True)
    args = parser.parse_args()

    data = run_probe(args.gcc)
    Path(args.out_defs).parent.mkdir(parents=True, exist_ok=True)
    Path(args.out_defs).write_text(emit_defs(data), encoding="utf-8", newline="\n")
    Path(args.out_stdint).parent.mkdir(parents=True, exist_ok=True)
    Path(args.out_stdint).write_text(emit_stdint(data), encoding="utf-8", newline="\n")
    print("defs + stdint generated")
    return 0


if __name__ == "__main__":
    sys.exit(main())