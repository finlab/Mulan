// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

// std.string.utf8 — table-free UTF-8 codec helpers over String bytes.
// A `Codepoint` is an integer in 0..0x10FFFF. UTF-8 encoding/decoding rejects the
// surrogate range 0xD800..0xDFFF, while the Unicode property/case tables accept it
// (category reports Surrogate) for callers that validate code units separately.

public type Codepoint = int;

public struct DecodedCodepoint {
    public Codepoint codepoint;
    public isize width;
}

private bool is_continuation(byte value) {
    const int raw = value as int;
    return raw >= 0x80 and raw <= 0xBF;
}

// Decode the UTF-8 sequence starting at byte `offset`. Returns `None` when `offset` is
// out of range or the bytes there are not one valid UTF-8 scalar sequence.
public Option<DecodedCodepoint> decode_at(const ref String text, isize offset) {
    const isize length = text.length();
    if offset < 0 or offset >= length { return None; }
    const int lead = text[offset] as int;
    if lead < 0x80 {
        return Some(DecodedCodepoint(codepoint = lead, width = 1));
    }
    isize width = 0;
    if lead >= 0xC2 and lead <= 0xDF {
        width = 2;
    } else if lead >= 0xE0 and lead <= 0xEF {
        width = 3;
    } else if lead >= 0xF0 and lead <= 0xF4 {
        width = 4;
    } else {
        return None;
    }
    if offset > length - width { return None; }
    const byte second = text[offset + 1];
    if not is_continuation(second) { return None; }
    const int second_value = second as int;
    const int second_bits = second_value & 0x3F;
    if lead == 0xE0 and second_value < 0xA0 { return None; }
    if lead == 0xED and second_value > 0x9F { return None; }
    if lead == 0xF0 and second_value < 0x90 { return None; }
    if lead == 0xF4 and second_value > 0x8F { return None; }
    if width == 2 {
        const int value = ((lead & 0x1F) << 6) | second_bits;
        return Some(DecodedCodepoint(codepoint = value, width = 2));
    }
    const byte third = text[offset + 2];
    if not is_continuation(third) { return None; }
    const int third_bits = (third as int) & 0x3F;
    if width == 3 {
        const int value = ((lead & 0x0F) << 12) | (second_bits << 6) | third_bits;
        return Some(DecodedCodepoint(codepoint = value, width = 3));
    }
    const byte fourth = text[offset + 3];
    if not is_continuation(fourth) { return None; }
    const int fourth_bits = (fourth as int) & 0x3F;
    const int value = ((lead & 0x07) << 18) | (second_bits << 12) |
                      (third_bits << 6) | fourth_bits;
    return Some(DecodedCodepoint(codepoint = value, width = 4));
}

// True when `offset` is in `0..text.length()` and does not split a UTF-8 sequence.
public bool is_char_boundary(const ref String text, isize offset) {
    const isize length = text.length();
    if offset < 0 or offset > length { return false; }
    if offset == 0 or offset == length { return true; }
    const byte value = text[offset];
    return ((value as int) & 0xC0) != 0x80;
}

// True when the whole string is a valid sequence of UTF-8 scalar values.
public bool is_valid(const ref String text) {
    isize offset = 0;
    const isize length = text.length();
    while offset < length {
        Option<DecodedCodepoint> decoded = decode_at(text, offset);
        match decoded {
            Some(value): { offset += value.width; }
            None: { return false; }
        }
    }
    return true;
}

// Encode a Unicode scalar into `buffer` at `offset`; returns the number of bytes written.
// Invalid scalars throw `InvalidOperationException`; a short buffer or bad offset throws
// `IndexException`.
public isize encode_into(byte[] buffer, isize offset, Codepoint codepoint) {
    if codepoint < 0 or codepoint > 0x10FFFF or
       (codepoint >= 0xD800 and codepoint <= 0xDFFF) {
        throw InvalidOperationException();
    }
    isize width = 1;
    if codepoint >= 0x80 {
        if codepoint <= 0x7FF {
            width = 2;
        } else if codepoint <= 0xFFFF {
            width = 3;
        } else {
            width = 4;
        }
    }
    if offset < 0 or offset > buffer.length() - width { throw IndexException(); }
    if width == 1 {
        buffer[offset] = codepoint as byte;
    } else if width == 2 {
        buffer[offset] = (0xC0 | (codepoint >> 6)) as byte;
        buffer[offset + 1] = (0x80 | (codepoint & 0x3F)) as byte;
    } else if width == 3 {
        buffer[offset] = (0xE0 | (codepoint >> 12)) as byte;
        buffer[offset + 1] = (0x80 | ((codepoint >> 6) & 0x3F)) as byte;
        buffer[offset + 2] = (0x80 | (codepoint & 0x3F)) as byte;
    } else {
        buffer[offset] = (0xF0 | (codepoint >> 18)) as byte;
        buffer[offset + 1] = (0x80 | ((codepoint >> 12) & 0x3F)) as byte;
        buffer[offset + 2] = (0x80 | ((codepoint >> 6) & 0x3F)) as byte;
        buffer[offset + 3] = (0x80 | (codepoint & 0x3F)) as byte;
    }
    return width;
}
