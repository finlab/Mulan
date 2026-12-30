// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use cstd.stdlib;
use cstd.locale;
use cstd.defs;

// std.parse — strict, locale-independent text-to-value parsing. See
// spec/lib_spec/parse-api.md.

public variant ParseError {
    Syntax isize;
    Range isize;
}

public extend ParseError {
    String to_string() const {
        return this.describe();
    }

    String describe() const {
        return match this {
            ParseError.Syntax(offset):
                f"parse syntax error at byte offset {offset}";
            ParseError.Range(offset):
                f"parse range error at byte offset {offset}";
        };
    }
}

private const ulong INT64_MIN_MAGNITUDE = 0x8000000000000000 as ulong;
private const ulong INT64_MAX_MAGNITUDE = 9223372036854775807 as ulong;
private const long INT64_MIN_VALUE = -9223372036854775807 - 1;

private const byte SIGN_PLUS = 43;
private const byte SIGN_MINUS = 45;
private const byte DIGIT_ZERO = 48;
private const byte DIGIT_NINE = 57;
private const byte DOT = 46;
private const byte EXPONENT_LOWER = 101;
private const byte EXPONENT_UPPER = 69;

private const byte BOOL_T = 116;
private const byte BOOL_R = 114;
private const byte BOOL_U = 117;
private const byte BOOL_E = 101;
private const byte BOOL_F = 102;
private const byte BOOL_A = 97;
private const byte BOOL_L = 108;
private const byte BOOL_S = 115;

private bool is_ascii_digit(byte value) {
    return value >= DIGIT_ZERO and value <= DIGIT_NINE;
}

// Decimal signed 64-bit integer: optional sign, one or more ASCII digits, no
// surrounding whitespace, underscores, prefixes, or trailing characters.
public Result<long, ParseError> parse_int(String text) {
    const isize total = text.length();
    if total == 0 { return Err(ParseError.Syntax(0)); }
    isize at = 0;
    bool negative = false;
    const byte first = text[0];
    if first == SIGN_PLUS or first == SIGN_MINUS {
        negative = first == SIGN_MINUS;
        at = 1;
    }
    const isize digits_start = at;
    if at >= total or not is_ascii_digit(text[at]) {
        return Err(ParseError.Syntax(at));
    }
    const ulong limit = if negative { INT64_MIN_MAGNITUDE } else { INT64_MAX_MAGNITUDE };
    const ulong limit_quotient = limit / 10;
    const ulong limit_remainder = limit % 10;
    ulong magnitude = 0;
    while at < total {
        const byte current = text[at];
        if not is_ascii_digit(current) { return Err(ParseError.Syntax(at)); }
        const ulong digit = (current as ulong) - (DIGIT_ZERO as ulong);
        if magnitude > limit_quotient or
           (magnitude == limit_quotient and digit > limit_remainder) {
            return Err(ParseError.Range(digits_start));
        }
        magnitude = magnitude * 10 + digit;
        at += 1;
    }
    if negative {
        if magnitude == INT64_MIN_MAGNITUDE { return Ok(INT64_MIN_VALUE); }
        return Ok(-(magnitude as long));
    }
    return Ok(magnitude as long);
}

// Decimal floating-point text: optional sign, a decimal mantissa with at least one
// digit on either side of an optional '.', and an optional decimal exponent. "inf",
// "nan", hexadecimal, underscores, and surrounding whitespace are rejected.
public Result<double, ParseError> parse_float(String text) {
    const isize total = text.length();
    if total == 0 { return Err(ParseError.Syntax(0)); }
    isize at = 0;
    if text[at] == SIGN_PLUS or text[at] == SIGN_MINUS { at += 1; }
    const isize digits_start = at;
    bool saw_digit = false;
    while at < total and is_ascii_digit(text[at]) {
        saw_digit = true;
        at += 1;
    }
    isize dot_at = -1;
    if at < total and text[at] == DOT {
        dot_at = at;
        at += 1;
        while at < total and is_ascii_digit(text[at]) {
            saw_digit = true;
            at += 1;
        }
    }
    if not saw_digit { return Err(ParseError.Syntax(digits_start)); }
    if at < total and (text[at] == EXPONENT_LOWER or text[at] == EXPONENT_UPPER) {
        const isize exponent_marker = at;
        at += 1;
        if at < total and (text[at] == SIGN_PLUS or text[at] == SIGN_MINUS) { at += 1; }
        const isize exponent_digits = at;
        while at < total and is_ascii_digit(text[at]) { at += 1; }
        if at == exponent_digits { return Err(ParseError.Syntax(exponent_marker)); }
    }
    if at != total { return Err(ParseError.Syntax(at)); }
    double value = 0.0;
    // PERF: the 0.1 float parse core is a strtod wrapper (implementation-policy.md §6).
    // strtod follows the process LC_NUMERIC decimal separator, so rewrite '.' to the
    // current separator before calling it; the public contract is locale-independent.
    // SAFETY: the scan above admitted only an optional sign, decimal digits, one '.', and a decimal exponent; the buffer is NUL-terminated.
    unsafe {
        lconv* conv = localeconv();
        char* separator = null;
        isize separator_length = 1;
        if conv != null and conv->decimal_point != null and conv->decimal_point[0] != 0 {
            separator = conv->decimal_point;
            isize n = 0;
            while n < 8 and separator[n] != 0 { n += 1; }
            if n > 0 { separator_length = n; }
        }
        isize buffer_length = total;
        if dot_at >= 0 and separator != null { buffer_length = total - 1 + separator_length; }
        byte[] buffer = new byte[buffer_length + 1];
        isize w = 0;
        for i in 0..total {
            if i == dot_at and separator != null {
                for k in 0..separator_length {
                    buffer[w] = separator[k] as byte;
                    w += 1;
                }
            } else {
                buffer[w] = text[i];
                w += 1;
            }
        }
        buffer[buffer_length] = 0;
        char* end = null;
        value = strtod((&buffer[0]) as char*, &end);
        if end == null or end != ((&buffer[0]) as char*) + buffer_length {
            return Err(ParseError.Syntax(0));
        }
    }
    if value - value != 0.0 { return Err(ParseError.Range(digits_start)); }
    return Ok(value);
}

// Strict lowercase "true" or "false"; any other input reports Syntax(0).
public Result<bool, ParseError> parse_bool(String text) {
    const isize total = text.length();
    if total == 4 and text[0] == BOOL_T and text[1] == BOOL_R and
       text[2] == BOOL_U and text[3] == BOOL_E {
        return Ok(true);
    }
    if total == 5 and text[0] == BOOL_F and text[1] == BOOL_A and
       text[2] == BOOL_L and text[3] == BOOL_S and text[4] == BOOL_E {
        return Ok(false);
    }
    return Err(ParseError.Syntax(0));
}
