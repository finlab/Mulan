// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use cstd.stdio;
use std.mem;

// std.string — the prelude `String` (v0) plus the byte-oriented API (S13.4.R02).
//
// Layout is a library implementation detail (`{char[] owner; char* data; isize len}`):
// `owner` empty means a static literal or a borrowed view; otherwise `data` points into
// `owner` and copying the value retains the owner array (S13.4.R02.2/3).

public const struct String {
    // A zero-length dynamic array handle without allocating an owner.
    private static char[] empty_owner() {
        char[] empty = [];
        return empty;
    }

    private const char[] owner = String.empty_owner();
    private const char* data = null;
    private const isize len = 0;

    // Compiler literal contract: static bytes plus a length. The bytes must outlive the
    // program (a string literal or an immortal define), and are never written through.
    /// # Safety
    /// `bytes` must remain readable for `count` bytes for the lifetime of the program.
    public static unsafe String __from_static(const char* bytes, isize count) {
        if count < 0 { throw IndexError(); }
        if count > 0 and bytes == null { throw NullReferenceError(); }
        char* data = null;
        // SAFETY: `bytes` is readable for the program lifetime by contract; String never writes through it.
        unsafe { data = bytes as char*; }
        String value = { null, data, count };
        return value;
    }

    // Library-internal constructor for an owned byte buffer (formatting, builders).
    public static String __from_owned(char[] owner, isize count) {
        if count < 0 or count > owner.length() { throw IndexError(); }
        char* view = null;
        if count > 0 {
            // SAFETY: `owner` has at least `count` bytes; String never writes through it.
            unsafe { view = &owner[0]; }
        }
        String value = { owner, view, count };
        return value;
    }

    // Copies a byte slice into a fresh owned buffer (UTF-8 is not validated).
    public static String from_bytes(const byte[] bytes) {
        if bytes.length() == 0 {
            String value = {};
            return value;
        }
        // SAFETY: the fresh buffer is exactly `bytes.length()` bytes; every byte is copied.
        unsafe {
            char[] buffer = new char[bytes.length()];
            for i in 0..bytes.length() { buffer[i] = bytes[i] as char; }
            String value = { buffer, &buffer[0], bytes.length() };
            return value;
        }
    }

    public isize length() const { return len; }

    public bool is_empty() const { return len == 0; }

    private byte byte_unchecked(isize index) const {
        // SAFETY: the caller guarantees `0 <= index < len`.
        unsafe { return data[index] as byte; }
    }

    // Checked byte access (S13.4.R02.11): out of range throws `IndexError`.
    public byte operator[](isize index) const {
        if index < 0 or index >= len { throw IndexError(); }
        // SAFETY: the index is in `0 ..< len`, so the byte belongs to the string.
        unsafe { return data[index] as byte; }
    }

    /// # Safety
    /// The caller must guarantee `0 <= index < length()`.
    public unsafe byte at(isize index) const {
        // SAFETY: the caller guarantees the index is in range.
        unsafe { return data[index] as byte; }
    }

    // UTF-8 code point at a code-point index. Out-of-range, truncated, overlong,
    // surrogate, and otherwise malformed sequences throw `IndexError`.
    public int char_at(isize index) const {
        if index < 0 { throw IndexError(); }
        isize offset = 0;
        isize count = 0;
        // SAFETY: every read is guarded by `offset + width <= len` before it happens.
        unsafe {
            while offset < len {
                int first = (data[offset] as byte) as int;
                isize width = 1;
                int code_point = first;
                if first >= 0x80 {
                    if first >= 0xC2 and first <= 0xDF {
                        width = 2;
                    } else if first >= 0xE0 and first <= 0xEF {
                        width = 3;
                    } else if first >= 0xF0 and first <= 0xF4 {
                        width = 4;
                    } else {
                        throw IndexError();
                    }
                }
                if offset + width > len { throw IndexError(); }
                if width >= 2 {
                    const int second = (data[offset + 1] as byte) as int;
                    if second < 0x80 or second > 0xBF { throw IndexError(); }
                    if first == 0xE0 and second < 0xA0 { throw IndexError(); }
                    if first == 0xED and second > 0x9F { throw IndexError(); }
                    if first == 0xF0 and second < 0x90 { throw IndexError(); }
                    if first == 0xF4 and second > 0x8F { throw IndexError(); }
                    if width >= 3 {
                        const int third = (data[offset + 2] as byte) as int;
                        if third < 0x80 or third > 0xBF { throw IndexError(); }
                    }
                    if width == 4 {
                        const int fourth = (data[offset + 3] as byte) as int;
                        if fourth < 0x80 or fourth > 0xBF { throw IndexError(); }
                    }
                }
                if width == 2 {
                    code_point = ((first & 0x1F) << 6) |
                                 (((data[offset + 1] as byte) as int) & 0x3F);
                } else if width == 3 {
                    code_point = ((first & 0x0F) << 12) |
                                 ((((data[offset + 1] as byte) as int) & 0x3F) << 6) |
                                 (((data[offset + 2] as byte) as int) & 0x3F);
                } else if width == 4 {
                    code_point = ((first & 0x07) << 18) |
                                 ((((data[offset + 1] as byte) as int) & 0x3F) << 12) |
                                 ((((data[offset + 2] as byte) as int) & 0x3F) << 6) |
                                 (((data[offset + 3] as byte) as int) & 0x3F);
                }
                if count == index { return code_point; }
                count += 1;
                offset += width;
            }
        }
        throw IndexError();
    }

    // NUL-terminated C copy; the caller owns the returned buffer (S13.4.R02.6).
    public char* cstr() const {
        // SAFETY: the std.mem block is exactly `len + 1` bytes; ownership is returned.
        unsafe {
            if len < 0 or len == 0x7FFFFFFFFFFFFFFF as isize {
                throw OutOfMemoryError();
            }
            const isize allocation_size = len + 1;
            char* copy = mu_alloc(allocation_size as usize) as char*;
            if copy == null { throw OutOfMemoryError(); }
            for i in 0..len { copy[i] = data[i]; }
            copy[len] = 0 as char;
            return copy;
        }
    }

    // Shares `owner`; the view stays valid for as long as any copy of the owner exists.
    public String substr(isize start, isize count) const {
        isize from = start;
        if from < 0 { from = 0; }
        if from > len { from = len; }
        isize remaining = len - from;
        isize take = count;
        if take < 0 { take = 0; }
        if take > remaining { take = remaining; }
        char* view = data;
        if from > 0 {
            // SAFETY: `from + take <= len`, so the view stays inside the same buffer.
            unsafe { view = data + from; }
        }
        String result = { owner, view, take };
        return result;
    }

    public String concat(String other) const {
        // SAFETY: the receiver stays alive for the call; `+` only reads it.
        unsafe { return *this + other; }
    }

    // Removes leading/trailing ASCII whitespace; the result shares the owner.
    public static String __repeat(const String s, isize count) {
        if count <= 0 or s.len == 0 { return ""; }
        const isize maximum = 0x7FFFFFFFFFFFFFFF as isize;
        if s.len > maximum / count { throw OutOfMemoryError(); }
        const isize total = s.len * count;
        // SAFETY: the fresh buffer holds `total` bytes and every byte is filled below.
        unsafe {
            char[] buffer = new char[total];
            isize at = 0;
            for i in 0..count {
                for j in 0..s.len {
                    buffer[at + j] = s.data[j];
                }
                at += s.len;
            }
            String result = { buffer, &buffer[0], total };
            return result;
        }
    }

    public String trim() const {
        isize begin = 0;
        isize end = len;
        while begin < end {
            const byte b = byte_unchecked(begin);
            if b != 32 and b != 9 and b != 10 and b != 13 and b != 11 and b != 12 { break; }
            begin += 1;
        }
        while end > begin {
            const byte b = byte_unchecked(end - 1);
            if b != 32 and b != 9 and b != 10 and b != 13 and b != 11 and b != 12 { break; }
            end -= 1;
        }
        return substr(begin, end - begin);
    }

    public String to_ascii_lower() const {
        if len == 0 {
            String empty = {};
            return empty;
        }
        // SAFETY: the fresh buffer is exactly `len` bytes and every byte is filled below.
        unsafe {
            char[] buffer = new char[len];
            for i in 0..len {
                const byte b = data[i] as byte;
                if b >= 65 and b <= 90 {
                    buffer[i] = (b + 32) as char;
                } else {
                    buffer[i] = b as char;
                }
            }
            String result = { buffer, &buffer[0], len };
            return result;
        }
    }

    // The first occurrence of `needle` in `count` bytes at `bytes`, at or after `from`,
    // as an absolute index, or -1. The split loops scan in place with this instead of
    // materializing a temporary view (`substr`) for every candidate position.
    /// # Safety
    /// `bytes` must point at `count` readable bytes for the whole call.
    private static unsafe isize find_in(const char* bytes, isize count, isize from,
                                        String needle) {
        if needle.length() == 0 { return from; }
        isize start = from;
        if start < 0 { start = 0; }
        if start > count { start = count; }
        const isize last = count - needle.length();
        while start <= last {
            bool matched = true;
            isize j = 0;
            while j < needle.length() {
                // SAFETY: the loop bounds keep `start + j` inside the readable bytes.
                unsafe {
                    if bytes[start + j] as byte != needle[j] { matched = false; break; }
                }
                j = j + 1;
            }
            if matched { return start; }
            start = start + 1;
        }
        return -1;
    }

    // Splits on every occurrence of `separator`. An empty separator returns the whole
    // string as a single element.
    public String[] split(String separator) const {
        if separator.length() == 0 {
            String[] single = new String[1];
            // SAFETY: the receiver is alive for the call; assignment copies the value.
            unsafe { single[0] = *this; }
            return single;
        }
        isize parts = 1;
        isize at = 0;
        while at <= len {
            isize found = -1;
            // SAFETY: the receiver's buffer holds `len` readable bytes for this call.
            unsafe { found = String.find_in(data, len, at, separator); }
            if found < 0 { break; }
            if parts == 0x7FFFFFFFFFFFFFFF as isize { throw OutOfMemoryError(); }
            parts += 1;
            at = found + separator.length();
        }
        String[] result = new String[parts];
        isize index = 0;
        at = 0;
        while index < parts - 1 {
            isize found = -1;
            // SAFETY: the receiver's buffer holds `len` readable bytes for this call.
            unsafe { found = String.find_in(data, len, at, separator); }
            result[index] = substr(at, found - at);
            index += 1;
            at = found + separator.length();
        }
        result[index] = substr(at, len - at);
        return result;
    }

    public static String operator+(String a, String b) {
        if a.len == 0 and b.len == 0 { return a; }
        // SAFETY: length addition is checked before allocating and copying either source.
        unsafe {
            if a.len < 0 { throw OutOfMemoryError(); }
            if b.len < 0 { throw OutOfMemoryError(); }
            if a.len > (0x7FFFFFFFFFFFFFFF as isize) - b.len {
                throw OutOfMemoryError();
            }
            const isize total = a.len + b.len;
            char[] buffer = new char[total];
            for i in 0..a.len { buffer[i] = a.data[i]; }
            for i in 0..b.len { buffer[i + a.len] = b.data[i]; }
            String result = { buffer, &buffer[0], total };
            return result;
        }
    }

    public static bool operator==(String a, String b) {
        if a.len != b.len { return false; }
        // SAFETY: both lengths are equal and every index is below that length.
        unsafe {
            for i in 0..a.len {
                if a.data[i] != b.data[i] { return false; }
            }
        }
        return true;
    }

    // Byte-wise unsigned lexicographic order.
    public static bool operator<(String a, String b) {
        const isize shortest = a.len if a.len < b.len else b.len;
        // SAFETY: every index is below the shorter length.
        unsafe {
            for i in 0..shortest {
                const byte left = a.data[i] as byte;
                const byte right = b.data[i] as byte;
                if left < right { return true; }
                if left > right { return false; }
            }
        }
        return a.len < b.len;
    }

    // f-string formatting (compiler lowering targets these; the format spec is parsed by
    // the compiler). `base` is 10, 16, or 8.
    public static String __format_int(long value, int base, bool uppercase, isize width,
                                      bool zero_pad, bool left_align) {
        return String.__format_integer(value as ulong, base, uppercase, width, zero_pad,
                                       left_align, false);
    }

    // Unsigned entry point for f-string interpolation. The integer bits of a value
    // above INT64_MAX are not representable as a `long`, so decimal formatting needs
    // the unsigned conversion; hex and octal are bit-preserving either way.
    public static String __format_uint(ulong value, int base, bool uppercase, isize width,
                                       bool zero_pad, bool left_align) {
        return String.__format_integer(value, base, uppercase, width, zero_pad,
                                       left_align, true);
    }

    // Shared integer formatting: builds the printf spec, renders through snprintf, and
    // assembles the owned result. `bits` carries the raw 64-bit value; decimal signed
    // output reinterprets it as `long` (INT64_MIN is left to snprintf), decimal unsigned
    // passes the bits through. Hex and octal are bit-preserving, so signedness is moot.
    private static String __format_integer(ulong bits, int base, bool uppercase, isize width,
                                           bool zero_pad, bool left_align, bool is_unsigned) {
        if width > (0x7FFFFFFF - 64) { throw OutOfMemoryError(); }
        char[48] format_buffer = [];
        // SAFETY: the format buffer fits every emitted character; snprintf only writes bounds.
        unsafe {
            int at = 0;
            format_buffer[at] = 37 as char;  // '%'
            at += 1;
            if left_align { format_buffer[at] = 45 as char; at += 1; }  // '-'
            if zero_pad { format_buffer[at] = 48 as char; at += 1; }    // '0'
            if width > 0 {
                char[24] digits = [];
                int digit_count = 0;
                isize remaining = width;
                while remaining > 0 {
                    digits[digit_count] = (48 + (remaining % 10) as int) as char;
                    digit_count += 1;
                    remaining /= 10;
                }
                while digit_count > 0 {
                    digit_count -= 1;
                    format_buffer[at] = digits[digit_count];
                    at += 1;
                }
            }
            format_buffer[at] = 108 as char;  // 'l'
            at += 1;
            format_buffer[at] = 108 as char;  // 'l'
            at += 1;
            if base == 16 {
                format_buffer[at] = 120 as char;  // 'x'
                if uppercase { format_buffer[at] = 88 as char; }  // 'X'
            } else if base == 8 {
                format_buffer[at] = 111 as char;  // 'o'
            } else if is_unsigned {
                format_buffer[at] = 117 as char;  // 'u'
            } else {
                format_buffer[at] = 100 as char;  // 'd'
            }
            at += 1;
            format_buffer[at] = 0 as char;

            isize size = width + 64;
            if size < 64 { size = 64; }
            char[] buffer = new char[size];
            int written = 0;
            if is_unsigned {
                written = snprintf(&buffer[0], size as usize, &format_buffer[0], bits);
            } else {
                written = snprintf(&buffer[0], size as usize, &format_buffer[0], bits as long);
            }
            isize actual = written;
            if actual < 0 { actual = 0; }
            if actual >= size { actual = size - 1; }
            String result = { buffer, &buffer[0], actual };
            return result;
        }
    }

    // `format` is 'f', 'e', or 'g'; `precision` -1 means the C default.
    public static String __format_float(double value, char format, int precision,
                                        isize width, bool zero_pad, bool left_align) {
        if format != 'f' and format != 'F' and format != 'e' and format != 'E' and
           format != 'g' and format != 'G' {
            throw InvalidOperationError();
        }
        if precision < -1 { throw InvalidOperationError(); }
        if width > (0x7FFFFFFF - 1024) or precision > 0x7FFFFFFF - 1024 {
            throw OutOfMemoryError();
        }
        char[48] format_buffer = [];
        // SAFETY: the format buffer fits every emitted character; snprintf only writes bounds.
        unsafe {
            int at = 0;
            format_buffer[at] = 37 as char;  // '%'
            at += 1;
            if left_align { format_buffer[at] = 45 as char; at += 1; }  // '-'
            if zero_pad { format_buffer[at] = 48 as char; at += 1; }    // '0'
            if width > 0 {
                char[24] digits = [];
                int digit_count = 0;
                isize remaining = width;
                while remaining > 0 {
                    digits[digit_count] = (48 + (remaining % 10) as int) as char;
                    digit_count += 1;
                    remaining /= 10;
                }
                while digit_count > 0 {
                    digit_count -= 1;
                    format_buffer[at] = digits[digit_count];
                    at += 1;
                }
            }
            if precision >= 0 {
                format_buffer[at] = 46 as char;  // '.'
                at += 1;
                char[16] digits = [];
                int digit_count = 0;
                int remaining = precision;
                if remaining == 0 {
                    digits[0] = 48 as char;
                    digit_count = 1;
                }
                while remaining > 0 {
                    digits[digit_count] = (48 + remaining % 10) as char;
                    digit_count += 1;
                    remaining /= 10;
                }
                while digit_count > 0 {
                    digit_count -= 1;
                    format_buffer[at] = digits[digit_count];
                    at += 1;
                }
            }
            format_buffer[at] = format;
            at += 1;
            format_buffer[at] = 0 as char;

            isize extra = 0;
            if precision > 0 { extra = precision; }
            isize size = width + extra + 512;
            char[] buffer = new char[size];
            int written = snprintf(&buffer[0], size as usize, &format_buffer[0], value);
            isize actual = written;
            if actual < 0 { actual = 0; }
            if actual >= size { actual = size - 1; }
            String result = { buffer, &buffer[0], actual };
            return result;
        }
    }

    // Pads to `width` with `fill`; align 0 = left, 1 = right, 2 = center.
    public static String __pad(String value, isize width, char fill, int align) {
        if width <= value.len { return value; }
        // SAFETY: the fresh buffer is exactly `width` bytes; every byte is written below.
        unsafe {
            char[] buffer = new char[width];
            for i in 0..width { buffer[i] = fill; }
            isize left_over = width - value.len;
            isize offset = 0;
            if align == 1 {
                offset = left_over;
            } else if align == 2 {
                offset = left_over / 2;
            }
            for i in 0..value.len { buffer[offset + i] = value.data[i]; }
            String result = { buffer, &buffer[0], width };
            return result;
        }
    }
}

// std.string — byte-oriented helpers (UTF-8/byte API, S02).

public bool starts_with(String s, String prefix) {
    if prefix.length() > s.length() { return false; }
    isize i = 0;
    while i < prefix.length() {
        if s[i] != prefix[i] { return false; }
        i = i + 1;
    }
    return true;
}

public bool ends_with(String s, String suffix) {
    if suffix.length() > s.length() { return false; }
    const isize offset = s.length() - suffix.length();
    isize i = 0;
    while i < suffix.length() {
        if s[offset + i] != suffix[i] { return false; }
        i = i + 1;
    }
    return true;
}

public isize index_of(String s, String needle) {
    if needle.length() == 0 { return 0; }
    if needle.length() > s.length() { return -1; }
    const isize last = s.length() - needle.length();
    isize start = 0;
    while start <= last {
        bool matched = true;
        isize j = 0;
        while j < needle.length() {
            if s[start + j] != needle[j] {
                matched = false;
                break;
            }
            j = j + 1;
        }
        if matched { return start; }
        start = start + 1;
    }
    return -1;
}

public bool contains(String s, String needle) {
    return index_of(s, needle) >= 0;
}

public String repeat(String s, isize count) {
    return String.__repeat(s, count);
}

// Amortized append-only byte builder; `to_string` copies the used prefix.
public struct StringBuilder {
    private char[] buffer;
    private isize used;

    public StringBuilder() {
        buffer = [];
        used = 0;
    }

    public StringBuilder(const ref StringBuilder other) {
        buffer = [];
        used = other.used;
        if used > 0 {
            // SAFETY: other.buffer holds used initialized bytes and the fresh buffer matches.
            unsafe {
                buffer = new char[used];
                for i in 0..used { buffer[i] = other.buffer[i]; }
            }
        }
    }

    public StringBuilder(move StringBuilder other) {
        buffer = other.buffer;
        used = other.used;
        other.buffer = [];
        other.used = 0;
    }

    public void operator=(const ref StringBuilder other) {
        isize copied = other.used;
        char[] fresh = [];
        if copied > 0 {
            // SAFETY: copy the source prefix before replacing this builder's buffer.
            unsafe {
                fresh = new char[copied];
                for i in 0..copied { fresh[i] = other.buffer[i]; }
            }
        }
        buffer = fresh;
        used = copied;
    }

    public void operator=(move StringBuilder other) {
        buffer = other.buffer;
        used = other.used;
        other.buffer = [];
        other.used = 0;
    }

    ~StringBuilder() { }

    public static StringBuilder with_capacity(isize capacity) {
        StringBuilder builder = StringBuilder();
        if capacity > 0 {
            // SAFETY: the fresh buffer is owned by the builder and never read unwritten.
            unsafe { builder.buffer = new char[capacity]; }
        }
        return builder;
    }

    public isize length() const { return used; }

    public void clear() { used = 0; }

    private void reserve(isize extra) {
        const isize maximum = 0x7FFFFFFFFFFFFFFF as isize;
        if extra < 0 or used < 0 or used > maximum - extra {
            throw OutOfMemoryError();
        }
        const isize needed = used + extra;
        if needed <= buffer.length() { return; }
        isize capacity = buffer.length();
        if capacity < 16 { capacity = 16; }
        while capacity < needed {
            if capacity > maximum / 2 {
                capacity = needed;
                break;
            }
            capacity *= 2;
        }
        // SAFETY: the fresh buffer is owned by the builder; the used prefix is copied.
        unsafe {
            char[] grown = new char[capacity];
            for i in 0..used { grown[i] = buffer[i]; }
            buffer = grown;
        }
    }

    public void append(String text) {
        reserve(text.length());
        // SAFETY: `reserve` guarantees room for `text.length()` bytes after `used`.
        unsafe {
            for i in 0..text.length() {
                buffer[used + i] = text[i] as char;
            }
        }
        used += text.length();
    }

    public void append_char(char value) {
        reserve(1);
        // SAFETY: `reserve` guarantees room for one more byte.
        unsafe { buffer[used] = value; }
        used += 1;
    }

    public String to_string() const {
        if used == 0 { return ""; }
        // SAFETY: the fresh buffer is exactly `used` bytes and the prefix is copied.
        unsafe {
            char[] copy = new char[used];
            for i in 0..used { copy[i] = buffer[i]; }
            return String.__from_owned(copy, used);
        }
    }
}
