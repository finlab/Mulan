// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.mem;
use std.core.string;
use std.string.ascii as ascii;
use std.string.utf8 as utf8;

// std.string — high-level String API, free byte helpers, and StringBuilder (S02/S13).
// Explicit `use std.string;` only: the implicit prelude is std.core.string, which owns
// `String`'s layout (including SSO) and the compiler-facing contract.

// Byte view cursor. Mulan's cursor protocol is next() -> bool + current() -> T.
public struct ByteCursor {
    private String source;
    private isize index;
    private byte current_byte;

    public ByteCursor(String source) {
        this.source = move source;
        this.index = 0;
        this.current_byte = 0 as byte;
    }

    public bool next() {
        if index >= this.source.length() { return false; }
        // SAFETY: index < length() was checked above; the cursor owns its String copy.
        unsafe { current_byte = this.source.at(index); }
        index += 1;
        return true;
    }

    public byte current() const {
        return current_byte;
    }
}

// Code-point view cursor over valid UTF-8. Malformed input throws `IndexError`.
public struct CodepointCursor {
    private String source;
    private isize offset;
    private utf8.Codepoint current_codepoint;

    public CodepointCursor(String source) {
        this.source = move source;
        this.offset = 0;
        this.current_codepoint = 0;
    }

    public bool next() {
        if offset >= source.length() { return false; }
        Option<utf8.DecodedCodepoint> decoded = utf8.decode_at(source, offset);
        match decoded {
            Some(value): {
                current_codepoint = value.codepoint;
                offset += value.width;
                return true;
            }
            None: { throw IndexError(); }
        }
        return false;
    }

    public utf8.Codepoint current() const {
        return current_codepoint;
    }
}

public extend String {
    // Unicode code point at a code-point index. Out-of-range, truncated, overlong,
    // surrogate, and otherwise malformed sequences throw `IndexError`.
    utf8.Codepoint codepoint_at(isize index) const {
        if index < 0 { throw IndexError(); }
        isize offset = 0;
        isize position = 0;
        const isize len = this.length();
        while offset < len {
            Option<utf8.DecodedCodepoint> decoded = utf8.decode_at(this, offset);
            match decoded {
                Some(value): {
                    if position == index { return value.codepoint; }
                    position += 1;
                    offset += value.width;
                }
                None: { throw IndexError(); }
            }
        }
        throw IndexError();
    }

    isize codepoint_count() const {
        isize offset = 0;
        isize count = 0;
        const isize len = this.length();
        while offset < len {
            Option<utf8.DecodedCodepoint> decoded = utf8.decode_at(this, offset);
            match decoded {
                Some(value): {
                    count += 1;
                    offset += value.width;
                }
                None: { throw IndexError(); }
            }
        }
        return count;
    }

    // Iterates Unicode code points. The cursor owns a copy of the string.
    CodepointCursor codepoints() const {
        // SAFETY: the receiver is live for this call; the cursor stores its own copy.
        unsafe { return CodepointCursor(*this); }
    }

    // Iterates raw bytes. `for b in s` also yields bytes through the index protocol.
    ByteCursor bytes() const {
        // SAFETY: the receiver is live for this call; the cursor stores its own copy.
        unsafe { return ByteCursor(*this); }
    }

    bool is_ascii() const {
        const isize len = this.length();
        for i in 0..len {
            const byte value = this[i];
            if not ascii.is_ascii(value) { return false; }
        }
        return true;
    }

    // NUL-terminated C copy; the caller owns the returned buffer (S13.4.R02.6).
    char* cstr() const {
        const isize len = this.length();
        // SAFETY: the std.mem block is exactly `len + 1` bytes; ownership is returned.
        unsafe {
            if len < 0 or len >= (0x7FFFFFFFFFFFFFFF as isize >> 2) {
                throw OutOfMemoryError();
            }
            const isize allocation_size = len + 1;
            char* copy = mu_alloc(allocation_size as usize) as char*;
            if copy == null { throw OutOfMemoryError(); }
            for i in 0..len { copy[i] = this[i] as char; }
            copy[len] = 0 as char;
            return copy;
        }
    }

    String concat(String other) const {
        // SAFETY: the receiver is a live value for the duration of this call.
        unsafe { return *this + other; }
    }

    // Removes leading/trailing ASCII whitespace; the result shares the backing when it
    // can (heap/static views) or is inline-copied otherwise.
    String trim() const {
        const isize len = this.length();
        isize begin = 0;
        isize end = len;
        while begin < end {
            const byte value = this[begin];
            if not ascii.is_whitespace(value) { break; }
            begin += 1;
        }
        while end > begin {
            const byte value = this[end - 1];
            if not ascii.is_whitespace(value) { break; }
            end -= 1;
        }
        return this.substr(begin, end - begin);
    }

    String trim_start() const {
        const isize len = this.length();
        isize begin = 0;
        while begin < len {
            const byte value = this[begin];
            if not ascii.is_whitespace(value) { break; }
            begin += 1;
        }
        return this.substr(begin, len - begin);
    }

    String trim_end() const {
        const isize len = this.length();
        isize end = len;
        while end > 0 {
            const byte value = this[end - 1];
            if not ascii.is_whitespace(value) { break; }
            end -= 1;
        }
        return this.substr(0, end);
    }

    String to_ascii_lower() const {
        const isize len = this.length();
        if len == 0 { return ""; }
        // SAFETY: the fresh buffer is exactly `len` bytes and every byte is filled below.
        unsafe {
            byte[] buffer = new byte[len];
            for i in 0..len {
                const byte value = this[i];
                buffer[i] = ascii.to_lower(value);
            }
            return String.__from_owned(buffer, len);
        }
    }

    String to_ascii_upper() const {
        const isize len = this.length();
        if len == 0 { return ""; }
        // SAFETY: the fresh buffer is exactly `len` bytes and every byte is filled below.
        unsafe {
            byte[] buffer = new byte[len];
            for i in 0..len {
                const byte value = this[i];
                buffer[i] = ascii.to_upper(value);
            }
            return String.__from_owned(buffer, len);
        }
    }

    // Splits on every occurrence of `separator`. An empty separator returns the whole
    // string as a single element.
    String[] split(String separator) const {
        String self = String();
        // SAFETY: the receiver is a live value for the duration of this call.
        unsafe { self = *this; }
        if separator.length() == 0 {
            String[] single = new String[1];
            single[0] = self;
            return single;
        }
        const isize len = self.length();
        isize parts = 1;
        isize at = 0;
        while at <= len {
            isize found = find_from(self, at, separator);
            if found < 0 { break; }
            if parts == 0x7FFFFFFFFFFFFFFF as isize { throw OutOfMemoryError(); }
            parts += 1;
            at = found + separator.length();
        }
        String[] result = new String[parts];
        isize index = 0;
        at = 0;
        while index < parts - 1 {
            isize found = find_from(self, at, separator);
            result[index] = self.substr(at, found - at);
            index += 1;
            at = found + separator.length();
        }
        result[index] = self.substr(at, len - at);
        return result;
    }
}

// The first occurrence of `needle` in `s` at or after `from`, or -1.
private isize find_from(String s, isize from, String needle) {
    if needle.length() == 0 { return from; }
    isize start = from;
    if start < 0 { start = 0; }
    if start > s.length() { start = s.length(); }
    const isize last = s.length() - needle.length();
    while start <= last {
        bool matched = true;
        isize j = 0;
        while j < needle.length() {
            if s[start + j] != needle[j] { matched = false; break; }
            j = j + 1;
        }
        if matched { return start; }
        start = start + 1;
    }
    return -1;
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

public Option<isize> index_of(String s, String needle) {
    const isize found = find_from(s, 0, needle);
    if found < 0 { return None; }
    return Some(found);
}

public bool contains(String s, String needle) {
    return find_from(s, 0, needle) >= 0;
}

public String repeat(String s, isize count) {
    if count <= 0 or s.length() == 0 { return ""; }
    const isize maximum = 0x7FFFFFFFFFFFFFFF as isize >> 2;
    if s.length() > maximum / count { throw OutOfMemoryError(); }
    const isize total = s.length() * count;
    // SAFETY: the fresh buffer holds `total` bytes and every byte is filled below.
    unsafe {
        byte[] buffer = new byte[total];
        isize at = 0;
        for i in 0..count {
            for j in 0..s.length() {
                buffer[at + j] = s[j];
            }
            at += s.length();
        }
        return String.__from_owned(buffer, total);
    }
}

// Amortized append-only byte builder; `to_string` copies the used prefix.
public struct StringBuilder {
    private byte[] buffer;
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
                buffer = new byte[used];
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
        byte[] fresh = [];
        if copied > 0 {
            // SAFETY: copy the source prefix before replacing this builder's buffer.
            unsafe {
                fresh = new byte[copied];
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
            unsafe { builder.buffer = new byte[capacity]; }
        }
        return builder;
    }

    public isize length() const { return used; }

    public void clear() { used = 0; }

    private void reserve(isize extra) {
        const isize maximum = 0x7FFFFFFFFFFFFFFF as isize;
        const isize max_length = maximum >> 2;
        if extra < 0 or used < 0 or extra > max_length or used > max_length - extra {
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
            byte[] grown = new byte[capacity];
            for i in 0..used { grown[i] = buffer[i]; }
            buffer = grown;
        }
    }

    public void append(String text) {
        reserve(text.length());
        // SAFETY: `reserve` guarantees room for `text.length()` bytes after `used`.
        unsafe {
            for i in 0..text.length() {
                buffer[used + i] = text[i];
            }
        }
        used += text.length();
    }

    public void append_char(char value) {
        reserve(1);
        // SAFETY: `reserve` guarantees room for one more byte.
        unsafe { buffer[used] = value as byte; }
        used += 1;
    }

    public String to_string() const {
        if used == 0 { return ""; }
        // SAFETY: the fresh buffer is exactly `used` bytes and the prefix is copied.
        unsafe {
            byte[] copy = new byte[used];
            for i in 0..used { copy[i] = buffer[i]; }
            return String.__from_owned(copy, used);
        }
    }
}
