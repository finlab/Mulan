// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.mem;
use std.core.string;
use std.cursors;
use std.string.ascii as ascii;
use std.string.utf8 as utf8;

// std.string — high-level String API, free byte helpers, and StringBuilder (S02/S13).
// Explicit `use std.string;` only: the implicit prelude is std.core.string, which owns
// `String`'s layout (including SSO) and the compiler-facing contract.

// Byte view cursor: `next()` returns the next byte or `None` at the end.
public struct ByteCursor {
    private String source;
    private isize index;

    public ByteCursor(String source) {
        this.source = move source;
        this.index = 0;
    }

    public Option<byte> next() {
        if index >= this.source.length() { return None; }
        byte value = 0 as byte;
        // SAFETY: index < length() was checked above; the cursor owns its String copy.
        unsafe { value = this.source.at(index); }
        index += 1;
        return Some(value);
    }
}

// Code-point view cursor over UTF-8. Malformed input throws `IndexError`.
public struct CodepointCursor {
    private String source;
    private isize offset;

    public CodepointCursor(String source) {
        this.source = move source;
        this.offset = 0;
    }

    public Option<utf8.Codepoint> next() {
        if offset >= this.source.length() { return None; }
        Option<utf8.DecodedCodepoint> decoded = utf8.decode_at(this.source, offset);
        match decoded {
            Some(value): {
                offset += value.width;
                return Some(value.codepoint);
            }
            None: { throw IndexError(); }
        }
        return None;
    }
}

// Splits `source` on `separator`; an empty separator yields the whole string once.
public struct SplitCursor : ICursor<String> {
    private String source;
    private String separator;
    private isize offset;
    private bool done;

    public SplitCursor(String source, String separator) {
        this.source = move source;
        this.separator = move separator;
        this.offset = 0;
        this.done = false;
    }

    public Option<String> next() {
        if done { return None; }
        const isize len = this.source.length();
        const isize sep_len = this.separator.length();
        if sep_len == 0 {
            done = true;
            return Some(this.source);
        }
        const isize found = find_from(this.source, offset, this.separator);
        if found < 0 {
            const isize start = offset;
            const isize remaining = len - start;
            done = true;
            offset = len;
            return Some(this.source.substr(start, remaining));
        }
        const String piece = this.source.substr(offset, found - offset);
        offset = found + sep_len;
        return Some(piece);
    }
}

// Splits `source` at any Unicode code point that appears in `separators`.
public struct SplitAnyCursor : ICursor<String> {
    private String source;
    private String separators;
    private isize offset;
    private bool done;

    public SplitAnyCursor(String source, String separators) {
        this.source = move source;
        this.separators = move separators;
        this.offset = 0;
        this.done = false;
    }

    private bool in_separators(int codepoint) {
        isize at = 0;
        const isize len = this.separators.length();
        while at < len {
            Option<utf8.DecodedCodepoint> decoded = utf8.decode_at(this.separators, at);
            match decoded {
                Some(value): {
                    if value.codepoint == codepoint { return true; }
                    at += value.width;
                }
                None: { throw IndexError(); }
            }
        }
        return false;
    }

    public Option<String> next() {
        if done { return None; }
        const isize len = this.source.length();
        if this.separators.length() == 0 {
            done = true;
            return Some(this.source);
        }
        const isize start = offset;
        isize i = offset;
        while i < len {
            Option<utf8.DecodedCodepoint> decoded = utf8.decode_at(this.source, i);
            int codepoint = 0;
            isize width = 0;
            match decoded {
                Some(value): {
                    codepoint = value.codepoint;
                    width = value.width;
                }
                None: { throw IndexError(); }
            }
            if this.in_separators(codepoint) {
                offset = i + width;
                return Some(this.source.substr(start, i - start));
            }
            i += width;
        }
        done = true;
        offset = len;
        return Some(this.source.substr(start, len - start));
    }
}

// Splits into non-empty fields on runs of ASCII whitespace (space, \t, \n, \r, \v, \f),
// omitting leading and trailing empty pieces.
public struct SplitWhitespaceCursor : ICursor<String> {
    private String source;
    private isize offset;
    private bool done;

    public SplitWhitespaceCursor(String source) {
        this.source = move source;
        this.offset = 0;
        this.done = false;
    }

    public Option<String> next() {
        if done { return None; }
        const isize len = this.source.length();
        isize start = offset;
        while start < len {
            const byte b = this.source[start];
            if not ascii.is_whitespace(b) { break; }
            start += 1;
        }
        if start >= len {
            done = true;
            offset = len;
            return None;
        }
        isize end = start;
        while end < len {
            const byte b = this.source[end];
            if ascii.is_whitespace(b) { break; }
            end += 1;
        }
        offset = end;
        return Some(this.source.substr(start, end - start));
    }
}

// Iterates lines split on LF or CRLF; a trailing terminator adds no empty line.
public struct LineCursor : ICursor<String> {
    private String source;
    private isize offset;
    private bool done;

    public LineCursor(String source) {
        this.source = move source;
        this.offset = 0;
        this.done = false;
    }

    public Option<String> next() {
        if done { return None; }
        const isize len = this.source.length();
        if offset >= len {
            done = true;
            return None;
        }
        isize at = offset;
        while at < len and this.source[at] != 10 {
            at += 1;
        }
        if at >= len {
            const isize start = offset;
            done = true;
            offset = len;
            return Some(this.source.substr(start, len - start));
        }
        isize end = at;
        if end > offset and this.source[end - 1] == 13 {
            end -= 1;
        }
        const isize start = offset;
        offset = at + 1;
        if offset >= len { done = true; }
        return Some(this.source.substr(start, end - start));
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

    // Splits on every occurrence of `separator`; an empty separator yields the whole
    // string once. The returned cursor is lazy and owns copies of both strings.
    SplitCursor split(String separator) const {
        String self = String();
        // SAFETY: the receiver is a live value for the duration of this call.
        unsafe { self = *this; }
        return SplitCursor(move self, move separator);
    }

    // Splits at any Unicode code point present in `separators`; an empty separator set
    // yields the whole string once.
    SplitAnyCursor split_any(String separators) const {
        String self = String();
        // SAFETY: the receiver is a live value for the duration of this call.
        unsafe { self = *this; }
        return SplitAnyCursor(move self, move separators);
    }

    // Splits into non-empty fields on runs of ASCII whitespace.
    SplitWhitespaceCursor split_whitespace() const {
        String self = String();
        // SAFETY: the receiver is a live value for the duration of this call.
        unsafe { self = *this; }
        return SplitWhitespaceCursor(move self);
    }

    // First/last `n` bytes; `n` beyond the string returns the whole string, and a byte
    // boundary inside a UTF-8 sequence or a negative `n` throws `IndexError`.
    String left(isize n) const {
        String self = String();
        // SAFETY: the receiver is a live value for the duration of this call.
        unsafe { self = *this; }
        if n < 0 { throw IndexError(); }
        if n >= self.length() { return self; }
        return self.substr(0, n);
    }

    String right(isize n) const {
        String self = String();
        // SAFETY: the receiver is a live value for the duration of this call.
        unsafe { self = *this; }
        if n < 0 { throw IndexError(); }
        const isize len = self.length();
        if n >= len { return self; }
        return self.substr(len - n, n);
    }

    // First/last `n` Unicode code points; `n` beyond the count returns the whole string.
    String codepoint_left(isize n) const {
        String self = String();
        // SAFETY: the receiver is a live value for the duration of this call.
        unsafe { self = *this; }
        if n < 0 { throw IndexError(); }
        if n == 0 { return ""; }
        const isize len = self.length();
        isize offset = 0;
        isize count = 0;
        while offset < len and count < n {
            Option<utf8.DecodedCodepoint> decoded = utf8.decode_at(self, offset);
            match decoded {
                Some(value): {
                    offset += value.width;
                    count += 1;
                }
                None: { throw IndexError(); }
            }
        }
        if offset >= len { return self; }
        return self.substr(0, offset);
    }

    String codepoint_right(isize n) const {
        String self = String();
        // SAFETY: the receiver is a live value for the duration of this call.
        unsafe { self = *this; }
        if n < 0 { throw IndexError(); }
        if n == 0 { return ""; }
        const isize total = self.codepoint_count();
        if n >= total { return self; }
        const isize skip = total - n;
        const isize len = self.length();
        isize offset = 0;
        isize count = 0;
        while offset < len and count < skip {
            Option<utf8.DecodedCodepoint> decoded = utf8.decode_at(self, offset);
            match decoded {
                Some(value): {
                    offset += value.width;
                    count += 1;
                }
                None: { throw IndexError(); }
            }
        }
        return self.substr(offset, len - offset);
    }

    // Byte-width padding; `fill` is a single ASCII character so the result stays valid
    // UTF-8. A width smaller than the current byte length returns the string unchanged.
    String left_pad(isize width, char fill = ' ') const {
        String self = String();
        // SAFETY: the receiver is a live value for the duration of this call.
        unsafe { self = *this; }
        if width < 0 { throw IndexError(); }
        const int raw_fill = fill as int;
        if raw_fill < 0 or raw_fill > 0x7F { throw InvalidOperationError(); }
        const isize len = self.length();
        if width <= len { return self; }
        const isize pad = width - len;
        // SAFETY: the fresh buffer is exactly `width` bytes and every byte is written below.
        unsafe {
            byte[] buffer = new byte[width];
            const byte fill_byte = fill as byte;
            for i in 0..pad { buffer[i] = fill_byte; }
            for i in 0..len { buffer[pad + i] = self[i]; }
            return String.__from_owned(buffer, width);
        }
    }

    String right_pad(isize width, char fill = ' ') const {
        String self = String();
        // SAFETY: the receiver is a live value for the duration of this call.
        unsafe { self = *this; }
        if width < 0 { throw IndexError(); }
        const int raw_fill = fill as int;
        if raw_fill < 0 or raw_fill > 0x7F { throw InvalidOperationError(); }
        const isize len = self.length();
        if width <= len { return self; }
        // SAFETY: the fresh buffer is exactly `width` bytes and every byte is written below.
        unsafe {
            byte[] buffer = new byte[width];
            for i in 0..len { buffer[i] = self[i]; }
            const byte fill_byte = fill as byte;
            for i in 0..(width - len) { buffer[len + i] = fill_byte; }
            return String.__from_owned(buffer, width);
        }
    }

    // Code-point-width padding; `width` counts Unicode code points and `fill` is any
    // valid Unicode scalar. A width not exceeding the current count returns the string.
    String codepoint_left_pad(isize width, utf8.Codepoint fill = 32) const {
        String self = String();
        // SAFETY: the receiver is a live value for the duration of this call.
        unsafe { self = *this; }
        if width < 0 { throw IndexError(); }
        byte[] fill_bytes = new byte[4];
        const isize fill_width = utf8.encode_into(fill_bytes, 0, fill);
        const isize count = self.codepoint_count();
        if width <= count { return self; }
        const isize pad = width - count;
        const isize len = self.length();
        const isize maximum = 0x7FFFFFFFFFFFFFFF as isize >> 2;
        if pad > (maximum - len) / fill_width { throw OutOfMemoryError(); }
        const isize total = len + pad * fill_width;
        // SAFETY: the fresh buffer is exactly `total` bytes and every byte is written below.
        unsafe {
            byte[] buffer = new byte[total];
            isize at = 0;
            for i in 0..pad {
                for j in 0..fill_width { buffer[at + j] = fill_bytes[j]; }
                at += fill_width;
            }
            for i in 0..len { buffer[at + i] = self[i]; }
            return String.__from_owned(buffer, total);
        }
    }

    String codepoint_right_pad(isize width, utf8.Codepoint fill = 32) const {
        String self = String();
        // SAFETY: the receiver is a live value for the duration of this call.
        unsafe { self = *this; }
        if width < 0 { throw IndexError(); }
        byte[] fill_bytes = new byte[4];
        const isize fill_width = utf8.encode_into(fill_bytes, 0, fill);
        const isize count = self.codepoint_count();
        if width <= count { return self; }
        const isize pad = width - count;
        const isize len = self.length();
        const isize maximum = 0x7FFFFFFFFFFFFFFF as isize >> 2;
        if pad > (maximum - len) / fill_width { throw OutOfMemoryError(); }
        const isize total = len + pad * fill_width;
        // SAFETY: the fresh buffer is exactly `total` bytes and every byte is written below.
        unsafe {
            byte[] buffer = new byte[total];
            for i in 0..len { buffer[i] = self[i]; }
            isize at = len;
            for i in 0..pad {
                for j in 0..fill_width { buffer[at + j] = fill_bytes[j]; }
                at += fill_width;
            }
            return String.__from_owned(buffer, total);
        }
    }

    // Splits into lines on LF or CRLF; a trailing line terminator does not produce an extra
    // empty line. A lone CR is kept as data.
    LineCursor lines() const {
        String self = String();
        // SAFETY: the receiver is a live value for the duration of this call.
        unsafe { self = *this; }
        return LineCursor(move self);
    }

    // Replaces every occurrence of `needle` with `replacement`. An empty needle is
    // rejected with `InvalidOperationError`.
    String replace(String needle, String replacement) const {
        String self = String();
        // SAFETY: the receiver is a live value for the duration of this call.
        unsafe { self = *this; }
        const isize needle_len = needle.length();
        if needle_len == 0 { throw InvalidOperationError(); }
        const isize repl_len = replacement.length();
        const isize len = self.length();
        isize occurrences = 0;
        isize at = 0;
        while at <= len {
            isize found = find_from(self, at, needle);
            if found < 0 { break; }
            if occurrences == 0x7FFFFFFFFFFFFFFF as isize { throw OutOfMemoryError(); }
            occurrences += 1;
            at = found + needle_len;
        }
        if occurrences == 0 { return self; }
        isize total = len;
        if repl_len >= needle_len {
            const isize growth = repl_len - needle_len;
            const isize maximum = 0x7FFFFFFFFFFFFFFF as isize >> 2;
            if growth > 0 and occurrences > (maximum - total) / growth {
                throw OutOfMemoryError();
            }
            total += occurrences * growth;
        } else {
            total -= occurrences * (needle_len - repl_len);
        }
        // SAFETY: the fresh buffer is exactly `total` bytes; every byte is written below.
        unsafe {
            byte[] buffer = new byte[total];
            isize out = 0;
            at = 0;
            while at <= len {
                isize found = find_from(self, at, needle);
                if found < 0 { break; }
                const isize before = found - at;
                for i in 0..before { buffer[out + i] = self[at + i]; }
                out += before;
                for i in 0..repl_len { buffer[out + i] = replacement[i]; }
                out += repl_len;
                at = found + needle_len;
            }
            const isize remaining = len - at;
            for i in 0..remaining { buffer[out + i] = self[at + i]; }
            out += remaining;
            return String.__from_owned(buffer, out);
        }
    }

    // Joins cursor elements with this string as the separator; the cursor is consumed.
    String join<T>(T parts) const where T: ICursor<String> {
        String self = String();
        // SAFETY: the receiver is a live value for the duration of this call.
        unsafe { self = *this; }
        StringBuilder builder = StringBuilder();
        bool first = true;
        while true {
            match parts.next() {
                Some(part): {
                    if not first { builder.append(self); }
                    builder.append(part);
                    first = false;
                }
                None: { break; }
            }
        }
        return builder.to_string();
    }

    // Joins a borrowed (const-ref) cursor such as Vector<String>.items(); the cursor is
    // consumed. Elements are copied into the builder through `current()`.
    String join<T>(T parts) const where T: IConstRefCursor<String> {
        String self = String();
        // SAFETY: the receiver is a live value for the duration of this call.
        unsafe { self = *this; }
        StringBuilder builder = StringBuilder();
        bool first = true;
        while parts.next() {
            if not first { builder.append(self); }
            builder.append(parts.current());
            first = false;
        }
        return builder.to_string();
    }

    bool starts_with(String prefix) const {
        if prefix.length() > this.length() { return false; }
        isize i = 0;
        while i < prefix.length() {
            if this[i] != prefix[i] { return false; }
            i += 1;
        }
        return true;
    }

    bool ends_with(String suffix) const {
        if suffix.length() > this.length() { return false; }
        const isize offset = this.length() - suffix.length();
        isize i = 0;
        while i < suffix.length() {
            if this[offset + i] != suffix[i] { return false; }
            i += 1;
        }
        return true;
    }

    // Returns the byte offset of the first occurrence (not a code-point index; use
    // `codepoint_count` / `codepoint_at` for code-point positions).
    Option<isize> index_of(String needle) const {
        const isize found = find_from(this, 0, needle);
        if found < 0 { return None; }
        return Some(found);
    }

    // Returns the byte offset of the last occurrence (byte offsets, not code points).
    Option<isize> last_index_of(String needle) const {
        const isize needle_len = needle.length();
        const isize len = this.length();
        if needle_len == 0 { return Some(len); }
        if needle_len > len { return None; }
        isize start = len - needle_len;
        while start >= 0 {
            bool matched = true;
            isize j = 0;
            while j < needle_len {
                if this[start + j] != needle[j] { matched = false; break; }
                j += 1;
            }
            if matched { return Some(start); }
            start -= 1;
        }
        return None;
    }

    bool contains(String needle) const {
        return find_from(this, 0, needle) >= 0;
    }

    String repeat(isize count) const {
        if count < 0 { throw IndexError(); }
        if count == 0 or this.length() == 0 { return ""; }
        const isize len = this.length();
        const isize maximum = 0x7FFFFFFFFFFFFFFF as isize >> 2;
        if len > maximum / count { throw OutOfMemoryError(); }
        const isize total = len * count;
        // SAFETY: the fresh buffer holds `total` bytes and every byte is filled below.
        unsafe {
            byte[] buffer = new byte[total];
            isize at = 0;
            for i in 0..count {
                for j in 0..len {
                    buffer[at + j] = this[j];
                }
                at += len;
            }
            return String.__from_owned(buffer, total);
        }
    }

    byte[] to_bytes() const {
        const isize len = this.length();
        byte[] bytes = new byte[len];
        for i in 0..len { bytes[i] = this[i]; }
        return bytes;
    }

    bool is_blank() const {
        const isize len = this.length();
        for i in 0..len {
            const byte value = this[i];
            if not ascii.is_whitespace(value) { return false; }
        }
        return true;
    }

    Option<String> strip_prefix(String prefix) const {
        if not this.starts_with(prefix) { return None; }
        const isize plen = prefix.length();
        return Some(this.substr(plen, this.length() - plen));
    }

    Option<String> strip_suffix(String suffix) const {
        if not this.ends_with(suffix) { return None; }
        return Some(this.substr(0, this.length() - suffix.length()));
    }

    // Centers in a byte target width (extra padding byte goes on the right).
    String center_pad(isize width, char fill = ' ') const {
        if width < 0 { throw IndexError(); }
        const int raw_fill = fill as int;
        if raw_fill < 0 or raw_fill > 0x7F { throw InvalidOperationError(); }
        const isize len = this.length();
        if width <= len {
            String copy = String();
            // SAFETY: the receiver is a live value for the duration of this call.
            unsafe { copy = *this; }
            return copy;
        }
        const isize pad = width - len;
        const isize left = pad / 2;
        const isize right = pad - left;
        // SAFETY: the fresh buffer is exactly `width` bytes and every byte is written below.
        unsafe {
            byte[] buffer = new byte[width];
            const byte fill_byte = fill as byte;
            for i in 0..left { buffer[i] = fill_byte; }
            for i in 0..len { buffer[left + i] = this[i]; }
            for i in 0..right { buffer[left + len + i] = fill_byte; }
            return String.__from_owned(buffer, width);
        }
    }

    // Centers in a code-point target width (extra padding code point goes on the right).
    String codepoint_center_pad(isize width, utf8.Codepoint fill = 32) const {
        if width < 0 { throw IndexError(); }
        byte[] fill_bytes = new byte[4];
        const isize fill_width = utf8.encode_into(fill_bytes, 0, fill);
        const isize count = this.codepoint_count();
        if width <= count {
            String copy = String();
            // SAFETY: the receiver is a live value for the duration of this call.
            unsafe { copy = *this; }
            return copy;
        }
        const isize pad = width - count;
        const isize left_pad = pad / 2;
        const isize right_pad = pad - left_pad;
        const isize len = this.length();
        const isize maximum = 0x7FFFFFFFFFFFFFFF as isize >> 2;
        if pad > (maximum - len) / fill_width { throw OutOfMemoryError(); }
        const isize total = len + pad * fill_width;
        // SAFETY: the fresh buffer is exactly `total` bytes and every byte is written below.
        unsafe {
            byte[] buffer = new byte[total];
            isize at = 0;
            for i in 0..left_pad {
                for j in 0..fill_width { buffer[at + j] = fill_bytes[j]; }
                at += fill_width;
            }
            for i in 0..len { buffer[at + i] = this[i]; }
            at += len;
            for i in 0..right_pad {
                for j in 0..fill_width { buffer[at + j] = fill_bytes[j]; }
                at += fill_width;
            }
            return String.__from_owned(buffer, total);
        }
    }
}

// The first occurrence of `needle` in `s` at or after `from`, or -1.
private isize find_from(const ref String s, isize from, const ref String needle) {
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

// Amortized append-only byte builder; `to_string` copies the used prefix.
public struct StringBuilder {
    private byte[] buffer;
    private isize used;

    public StringBuilder() noexcept {
        buffer = [];
        used = 0;
    }

    public StringBuilder(const ref StringBuilder other) noexcept {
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

    public StringBuilder(move StringBuilder other) noexcept {
        buffer = other.buffer;
        used = other.used;
        other.buffer = [];
        other.used = 0;
    }

    public void operator=(const ref StringBuilder other) noexcept {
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

    public void operator=(move StringBuilder other) noexcept {
        if (&other == this) { return; }
        buffer = other.buffer;
        used = other.used;
        other.buffer = [];
        other.used = 0;
    }

    ~StringBuilder() noexcept { }

    public static StringBuilder with_capacity(isize capacity) {
        if capacity < 0 { throw InvalidOperationError(); }
        StringBuilder builder = StringBuilder();
        if capacity > 0 {
            // SAFETY: the fresh buffer is owned by the builder and never read unwritten.
            unsafe { builder.buffer = new byte[capacity]; }
        }
        return move builder;
    }

    public isize length() const { return used; }

    public isize capacity() const { return buffer.length(); }

    public void clear() { used = 0; }

    // Ensures room for `additional` more bytes after the current used length.
    public void reserve(isize additional) {
        ensure_extra(additional);
    }

    // Keeps the first `new_length` bytes; values beyond the current length are ignored.
    public void truncate(isize new_length) {
        if new_length < 0 { throw IndexError(); }
        if new_length < used { used = new_length; }
    }

    private void ensure_extra(isize extra) {
        const isize maximum = 0x7FFFFFFFFFFFFFFF as isize;
        const isize max_length = maximum >> 2;
        if extra < 0 or used < 0 { throw InvalidOperationError(); }
        if extra > max_length or used > max_length - extra {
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
        ensure_extra(text.length());
        // SAFETY: `ensure_extra` guarantees room for `text.length()` bytes after `used`.
        unsafe {
            for i in 0..text.length() {
                buffer[used + i] = text[i];
            }
        }
        used += text.length();
    }

    public void append_char(char value) {
        const int raw = value as int;
        if raw < 0 or raw > 0x7F { throw InvalidOperationError(); }
        ensure_extra(1);
        // SAFETY: `ensure_extra` guarantees room for one more byte.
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
