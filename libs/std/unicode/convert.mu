// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.string.utf8;

// std.unicode.convert — UTF-8 / UTF-16 / UTF-32 conversion.
// UTF-16 is exposed as `ushort` code units and UTF-32 as `Codepoint` scalars; the
// `_le` / `_be` forms serialize those units as bytes in the named byte order.
// No BOM is added or removed: U+FEFF is ordinary data in both directions.

// `unit_index` is the position of the first ill-formed UTF-16 code unit. For byte-order
// inputs it still counts 16-bit code units, so the byte offset is `unit_index * 2`;
// odd-length input is reported at `length / 2`, where the truncated unit starts.
public const struct Utf16Error : IFormattable {
    public const isize unit_index;

    public String describe() const {
        return f"invalid UTF-16 at unit index {unit_index}";
    }

    public String to_string() const {
        return this.describe();
    }
}

// `unit_index` is the position of the first code point that is not a Unicode scalar value
// (negative, above U+10FFFF, or a surrogate). For byte-order inputs it counts
// 32-bit code units (`byte offset = unit_index * 4`); input whose length is not a multiple
// of 4 is reported at `length / 4`, where the truncated unit starts.
public const struct Utf32Error : IFormattable {
    public const isize unit_index;

    public String describe() const {
        return f"invalid UTF-32 at unit index {unit_index}";
    }

    public String to_string() const {
        return this.describe();
    }
}

private bool __is_scalar(long value) {
    return value >= 0 and value <= 0x10FFFF and
           (value < 0xD800 or value > 0xDFFF);
}

private isize __utf8_width(int codepoint) {
    if codepoint <= 0x7F { return 1; }
    if codepoint <= 0x7FF { return 2; }
    if codepoint <= 0xFFFF { return 3; }
    return 4;
}

private isize __utf16_units(int codepoint) {
    if codepoint > 0xFFFF { return 2; }
    return 1;
}

// Code units consumed by a well-formed UTF-16 sequence starting at `first` (1 or 2),
// or 0 when `first` is ill-formed.
private isize __utf16_width(int first, int second, bool has_second) {
    if first >= 0xD800 and first <= 0xDBFF {
        if not has_second or second < 0xDC00 or second > 0xDFFF { return 0; }
        return 2;
    }
    if first >= 0xDC00 and first <= 0xDFFF { return 0; }
    return 1;
}

private int __utf16_scalar(int first, int second) {
    if first >= 0xD800 and first <= 0xDBFF {
        return 0x10000 + ((first - 0xD800) << 10) + (second - 0xDC00);
    }
    return first;
}

private int __read_u16_le(const byte[] bytes, isize offset) {
    return (bytes[offset] as int) | ((bytes[offset + 1] as int) << 8);
}

private int __read_u16_be(const byte[] bytes, isize offset) {
    return ((bytes[offset] as int) << 8) | (bytes[offset + 1] as int);
}

// 32-bit reads assemble in `long` so any byte pattern, including one with the top bit
// set, is representable without checked signed overflow.
private long __read_u32_le(const byte[] bytes, isize offset) {
    const long b0 = bytes[offset] as long;
    const long b1 = bytes[offset + 1] as long;
    const long b2 = bytes[offset + 2] as long;
    const long b3 = bytes[offset + 3] as long;
    return b0 | (b1 << 8) | (b2 << 16) | (b3 << 24);
}

private long __read_u32_be(const byte[] bytes, isize offset) {
    const long b0 = bytes[offset] as long;
    const long b1 = bytes[offset + 1] as long;
    const long b2 = bytes[offset + 2] as long;
    const long b3 = bytes[offset + 3] as long;
    return (b0 << 24) | (b1 << 16) | (b2 << 8) | b3;
}

private void __write_u16_le(byte[] bytes, isize offset, int code_unit) {
    bytes[offset] = (code_unit & 0xFF) as byte;
    bytes[offset + 1] = ((code_unit >> 8) & 0xFF) as byte;
}

private void __write_u16_be(byte[] bytes, isize offset, int code_unit) {
    bytes[offset] = ((code_unit >> 8) & 0xFF) as byte;
    bytes[offset + 1] = (code_unit & 0xFF) as byte;
}

private void __write_u32_le(byte[] bytes, isize offset, int codepoint) {
    bytes[offset] = (codepoint & 0xFF) as byte;
    bytes[offset + 1] = ((codepoint >> 8) & 0xFF) as byte;
    bytes[offset + 2] = ((codepoint >> 16) & 0xFF) as byte;
    bytes[offset + 3] = ((codepoint >> 24) & 0xFF) as byte;
}

private void __write_u32_be(byte[] bytes, isize offset, int codepoint) {
    bytes[offset] = ((codepoint >> 24) & 0xFF) as byte;
    bytes[offset + 1] = ((codepoint >> 16) & 0xFF) as byte;
    bytes[offset + 2] = ((codepoint >> 8) & 0xFF) as byte;
    bytes[offset + 3] = (codepoint & 0xFF) as byte;
}

public extend String {
    // Malformed UTF-8 in the receiver throws `IndexException`, like the other code-point
    // operations on `String`.
    ushort[] to_utf16() const {
        const isize length = this.length();
        isize units_count = 0;
        isize offset = 0;
        while offset < length {
            Option<utf8.DecodedCodepoint> decoded = utf8.decode_at(this, offset);
            match decoded {
                Some(value): {
                    offset += value.width;
                    units_count += __utf16_units(value.codepoint as int);
                }
                None: { throw IndexException(); }
            }
        }
        ushort[] units = new ushort[units_count];
        offset = 0;
        isize at = 0;
        while offset < length {
            Option<utf8.DecodedCodepoint> decoded = utf8.decode_at(this, offset);
            match decoded {
                Some(value): {
                    offset += value.width;
                    const int codepoint = value.codepoint as int;
                    if codepoint <= 0xFFFF {
                        units[at] = codepoint as ushort;
                        at += 1;
                    } else {
                        const int rest = codepoint - 0x10000;
                        units[at] = (0xD800 + (rest >> 10)) as ushort;
                        units[at + 1] = (0xDC00 + (rest & 0x3FF)) as ushort;
                        at += 2;
                    }
                }
                None: { throw IndexException(); }
            }
        }
        return units;
    }

    byte[] to_utf16_le() const {
        ushort[] units = to_utf16();
        const isize count = units.length();
        byte[] bytes = new byte[count * 2];
        for i in 0..count {
            __write_u16_le(bytes, i * 2, units[i] as int);
        }
        return bytes;
    }

    byte[] to_utf16_be() const {
        ushort[] units = to_utf16();
        const isize count = units.length();
        byte[] bytes = new byte[count * 2];
        for i in 0..count {
            __write_u16_be(bytes, i * 2, units[i] as int);
        }
        return bytes;
    }

    utf8.Codepoint[] to_utf32() const {
        const isize length = this.length();
        isize count = 0;
        isize offset = 0;
        while offset < length {
            Option<utf8.DecodedCodepoint> decoded = utf8.decode_at(this, offset);
            match decoded {
                Some(value): {
                    offset += value.width;
                    count += 1;
                }
                None: { throw IndexException(); }
            }
        }
        utf8.Codepoint[] codepoints = new utf8.Codepoint[count];
        offset = 0;
        isize at = 0;
        while offset < length {
            Option<utf8.DecodedCodepoint> decoded = utf8.decode_at(this, offset);
            match decoded {
                Some(value): {
                    offset += value.width;
                    codepoints[at] = value.codepoint;
                    at += 1;
                }
                None: { throw IndexException(); }
            }
        }
        return codepoints;
    }

    byte[] to_utf32_le() const {
        utf8.Codepoint[] codepoints = to_utf32();
        const isize count = codepoints.length();
        byte[] bytes = new byte[count * 4];
        for i in 0..count {
            __write_u32_le(bytes, i * 4, codepoints[i]);
        }
        return bytes;
    }

    byte[] to_utf32_be() const {
        utf8.Codepoint[] codepoints = to_utf32();
        const isize count = codepoints.length();
        byte[] bytes = new byte[count * 4];
        for i in 0..count {
            __write_u32_be(bytes, i * 4, codepoints[i]);
        }
        return bytes;
    }
}

public Result<String, Utf16Error> from_utf16(const ushort[] units) {
    const isize count = units.length();
    isize at = 0;
    isize byte_count = 0;
    while at < count {
        const int first = units[at] as int;
        const bool has_second = at + 1 < count;
        int second = 0;
        if has_second { second = units[at + 1] as int; }
        const isize width = __utf16_width(first, second, has_second);
        if width == 0 { return Err(Utf16Error(unit_index = at)); }
        byte_count += __utf8_width(__utf16_scalar(first, second));
        at += width;
    }
    byte[] buffer = new byte[byte_count];
    at = 0;
    isize written = 0;
    while at < count {
        const int first = units[at] as int;
        const bool has_second = at + 1 < count;
        int second = 0;
        if has_second { second = units[at + 1] as int; }
        const isize width = __utf16_width(first, second, has_second);
        written += utf8.encode_into(buffer, written, __utf16_scalar(first, second));
        at += width;
    }
    return Ok(String.__from_owned(buffer, written));
}

public Result<String, Utf16Error> from_utf16_le(const byte[] bytes) {
    const isize length = bytes.length();
    if length % 2 != 0 { return Err(Utf16Error(unit_index = length / 2)); }
    const isize count = length / 2;
    ushort[] units = new ushort[count];
    for i in 0..count {
        units[i] = __read_u16_le(bytes, i * 2) as ushort;
    }
    return from_utf16(units);
}

public Result<String, Utf16Error> from_utf16_be(const byte[] bytes) {
    const isize length = bytes.length();
    if length % 2 != 0 { return Err(Utf16Error(unit_index = length / 2)); }
    const isize count = length / 2;
    ushort[] units = new ushort[count];
    for i in 0..count {
        units[i] = __read_u16_be(bytes, i * 2) as ushort;
    }
    return from_utf16(units);
}

public bool is_valid_utf16(const ushort[] units) {
    const isize count = units.length();
    isize at = 0;
    while at < count {
        const int first = units[at] as int;
        const bool has_second = at + 1 < count;
        int second = 0;
        if has_second { second = units[at + 1] as int; }
        const isize width = __utf16_width(first, second, has_second);
        if width == 0 { return false; }
        at += width;
    }
    return true;
}

private bool __is_valid_utf16_bytes(const byte[] bytes, bool little_endian) {
    const isize length = bytes.length();
    if length % 2 != 0 { return false; }
    const isize count = length / 2;
    isize at = 0;
    while at < count {
        int first = 0;
        int second = 0;
        if little_endian { first = __read_u16_le(bytes, at * 2); }
        else { first = __read_u16_be(bytes, at * 2); }
        const bool has_second = at + 1 < count;
        if has_second {
            if little_endian { second = __read_u16_le(bytes, (at + 1) * 2); }
            else { second = __read_u16_be(bytes, (at + 1) * 2); }
        }
        const isize width = __utf16_width(first, second, has_second);
        if width == 0 { return false; }
        at += width;
    }
    return true;
}

public bool is_valid_utf16_le(const byte[] bytes) {
    return __is_valid_utf16_bytes(bytes, true);
}

public bool is_valid_utf16_be(const byte[] bytes) {
    return __is_valid_utf16_bytes(bytes, false);
}

public Result<String, Utf32Error> from_utf32(const utf8.Codepoint[] codepoints) {
    const isize count = codepoints.length();
    isize byte_count = 0;
    for i in 0..count {
        const int value = codepoints[i];
        if not __is_scalar(value as long) { return Err(Utf32Error(unit_index = i)); }
        byte_count += __utf8_width(value);
    }
    byte[] buffer = new byte[byte_count];
    isize written = 0;
    for i in 0..count {
        written += utf8.encode_into(buffer, written, codepoints[i]);
    }
    return Ok(String.__from_owned(buffer, written));
}

private Result<String, Utf32Error> __from_utf32_bytes(const byte[] bytes, bool little_endian) {
    const isize length = bytes.length();
    if length % 4 != 0 { return Err(Utf32Error(unit_index = length / 4)); }
    const isize count = length / 4;
    utf8.Codepoint[] codepoints = new utf8.Codepoint[count];
    for i in 0..count {
        long value = 0;
        if little_endian { value = __read_u32_le(bytes, i * 4); }
        else { value = __read_u32_be(bytes, i * 4); }
        if not __is_scalar(value) { return Err(Utf32Error(unit_index = i)); }
        codepoints[i] = value as int;
    }
    return from_utf32(codepoints);
}

public Result<String, Utf32Error> from_utf32_le(const byte[] bytes) {
    return __from_utf32_bytes(bytes, true);
}

public Result<String, Utf32Error> from_utf32_be(const byte[] bytes) {
    return __from_utf32_bytes(bytes, false);
}

public bool is_valid_utf32(const utf8.Codepoint[] codepoints) {
    for i in 0..codepoints.length() {
        if not __is_scalar(codepoints[i] as long) { return false; }
    }
    return true;
}

private bool __is_valid_utf32_bytes(const byte[] bytes, bool little_endian) {
    const isize length = bytes.length();
    if length % 4 != 0 { return false; }
    const isize count = length / 4;
    for i in 0..count {
        long value = 0;
        if little_endian { value = __read_u32_le(bytes, i * 4); }
        else { value = __read_u32_be(bytes, i * 4); }
        if not __is_scalar(value) { return false; }
    }
    return true;
}

public bool is_valid_utf32_le(const byte[] bytes) {
    return __is_valid_utf32_bytes(bytes, true);
}

public bool is_valid_utf32_be(const byte[] bytes) {
    return __is_valid_utf32_bytes(bytes, false);
}
