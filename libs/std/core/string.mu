// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use cstd.stdio;

// std.core.string — the compiler-facing `String` core (S13.4.R02).
//
// String is a `const struct` with library-defined layout. The compiler only relies on
// type identity and the contract methods `__from_static`, `__format_int`,
// `__format_uint`, `__format_float`, and `__pad`.
//
// SSO layout (32 bytes, 8-byte aligned):
//   { char[] owner; isize meta; union { char[16] inline_buf; char* ext; }; }
//   - meta low 2 bits: kind (0 = inline, 1 = static literal view, 2 = heap owner)
//   - meta >> 2: byte length
//   - inline kind: bytes live in the 16-byte inline_buf; owner is null
//   - static kind: ext points at immortal static bytes; owner is null
//   - heap kind: owner is an RC char[] buffer; ext points into it
// Derived field lifecycle handles retain/release of `owner`; inline and static strings
// hold no owner. A substring of a heap/static String shares its backing; a substring of
// an inline String is copied.

private const isize __SSO_CAPACITY = 16;
private const isize __KIND_MASK = 3;
private const isize __KIND_INLINE = 0;
private const isize __KIND_STATIC = 1;
private const isize __KIND_HEAP = 2;
private const isize __MAX_LENGTH = 0x7FFFFFFFFFFFFFFF as isize >> 2;

public const struct String {
    private const char[] owner = null;
    private const isize meta = 0;
    private union {
        char[16] inline_buf;
        char* ext;
    };

    private isize kind() const { return meta & __KIND_MASK; }

    private byte byte_unchecked(isize index) const {
        if kind() == __KIND_INLINE {
            return inline_buf[index] as byte;
        }
        // SAFETY: caller guarantees 0 <= index < length(); ext points at length bytes.
        unsafe { return ext[index] as byte; }
    }

    private static String __make_inline(const char* bytes, isize count) {
        char[16] local = [];
        // SAFETY: count <= __SSO_CAPACITY and bytes is readable for count bytes.
        unsafe {
            for i in 0..count { local[i] = bytes[i]; }
        }
        String value = { owner = null, meta = (count << 2) | __KIND_INLINE,
                         inline_buf = local };
        return value;
    }

    private static String __copy_bytes(const char* bytes, isize count) {
        if count <= 0 {
            String empty = {};
            return empty;
        }
        if count <= __SSO_CAPACITY {
            return String.__make_inline(bytes, count);
        }
        // SAFETY: fresh buffer holds count bytes; every byte is copied below.
        unsafe {
            char[] buffer = new char[count];
            for i in 0..count { buffer[i] = bytes[i]; }
            char* pointer = &buffer[0];
            String value = { owner = buffer, meta = (count << 2) | __KIND_HEAP,
                             ext = pointer };
            return value;
        }
    }

    // Compiler literal contract: static bytes plus a length. Short literals are copied
    // inline; longer ones become an immortal static view.
    /// # Safety
    /// `bytes` must remain readable for `count` bytes for the lifetime of the program.
    public static unsafe String __from_static(const char* bytes, isize count) {
        if count < 0 { throw IndexError(); }
        if count > 0 and bytes == null { throw NullReferenceError(); }
        if count == 0 {
            String empty = {};
            return empty;
        }
        if count > __MAX_LENGTH { throw OutOfMemoryError(); }
        if count <= __SSO_CAPACITY { return String.__make_inline(bytes, count); }
        char* pointer = null;
        // SAFETY: `bytes` is readable for the program lifetime by contract; String never writes through it.
        unsafe { pointer = bytes as char*; }
        String value = { owner = null, meta = (count << 2) | __KIND_STATIC,
                         ext = pointer };
        return value;
    }

    // Library-internal constructor for an owned byte buffer (formatting, builders).
    // Short buffers are copied inline (the passed owner is released by the caller);
    // longer buffers keep the owner.
    public static String __from_owned(char[] owner, isize count) {
        if count < 0 or count > owner.length() { throw IndexError(); }
        if count == 0 {
            String empty = {};
            return empty;
        }
        if count > __MAX_LENGTH { throw OutOfMemoryError(); }
        if count <= __SSO_CAPACITY {
            char[16] local = [];
            for i in 0..count { local[i] = owner[i] as char; }
            String value = { owner = null, meta = (count << 2) | __KIND_INLINE,
                             inline_buf = local };
            return value;
        }
        char* pointer = null;
        // SAFETY: `owner` has at least `count` bytes and is stored in the result.
        unsafe { pointer = &owner[0]; }
        String value = { owner = owner, meta = (count << 2) | __KIND_HEAP, ext = pointer };
        return value;
    }

    // Copies a byte slice into a String (SSO when short; UTF-8 is not validated).
    public static String from_bytes(const byte[] bytes) {
        const isize count = bytes.length();
        if count == 0 {
            String empty = {};
            return empty;
        }
        if count > __MAX_LENGTH { throw OutOfMemoryError(); }
        if count <= __SSO_CAPACITY {
            char[16] local = [];
            for i in 0..count { local[i] = bytes[i] as char; }
            String value = { owner = null, meta = (count << 2) | __KIND_INLINE,
                             inline_buf = local };
            return value;
        }
        // SAFETY: the fresh buffer is exactly `bytes.length()` bytes; every byte is copied.
        unsafe {
            char[] buffer = new char[count];
            for i in 0..count { buffer[i] = bytes[i] as char; }
            char* pointer = &buffer[0];
            String value = { owner = buffer, meta = (count << 2) | __KIND_HEAP,
                             ext = pointer };
            return value;
        }
    }

    public isize length() const { return meta >> 2; }

    // Compiler-facing message contract used by the uncaught-exception reporter; keeps the
    // compiler independent of String's layout. `__message_data` never allocates.
    public isize __message_len() const { return meta >> 2; }

    /// # Safety
    /// The returned pointer is valid while this String is alive and must only be read.
    public unsafe char* __message_data() const {
        if kind() == __KIND_INLINE {
            // SAFETY: inline_buf lives inside this String for the call; the contract is read-only.
            unsafe { return (&inline_buf[0]) as char*; }
        }
        // SAFETY: non-inline strings store a readable backing pointer in ext.
        unsafe { return ext; }
    }

    public bool is_empty() const { return length() == 0; }

    // Checked byte access (S13.4.R02.11): out of range throws `IndexError`.
    public byte operator[](isize index) const {
        if index < 0 or index >= length() { throw IndexError(); }
        return byte_unchecked(index);
    }

    /// # Safety
    /// The caller must guarantee `0 <= index < length()`.
    public unsafe byte at(isize index) const {
        return byte_unchecked(index);
    }

    // Byte substring view. Heap/static backing is shared O(1); inline backing is copied
    // (and becomes inline again when it fits).
    public String substr(isize start, isize count) const {
        isize from = start;
        if from < 0 { from = 0; }
        if from > length() { from = length(); }
        const isize remaining = length() - from;
        isize take = count;
        if take < 0 { take = 0; }
        if take > remaining { take = remaining; }
        if take == 0 {
            String empty = {};
            return empty;
        }
        const isize k = kind();
        if k == __KIND_INLINE {
            // SAFETY: from + take <= length(), so the inline slice is readable.
            unsafe { return String.__copy_bytes(&inline_buf[from], take); }
        }
        char* view = null;
        // SAFETY: non-inline strings store a readable backing pointer in ext.
        unsafe { view = ext; }
        if from > 0 {
            // SAFETY: from < length(), so the offset stays inside the backing bytes.
            unsafe { view = ext + from; }
        }
        if k == __KIND_HEAP {
            String result = { owner = owner, meta = (take << 2) | __KIND_HEAP, ext = view };
            return result;
        }
        String result = { owner = null, meta = (take << 2) | __KIND_STATIC, ext = view };
        return result;
    }

    public static String operator+(String a, String b) {
        const isize left = a.length();
        const isize right = b.length();
        if left == 0 and right == 0 {
            String empty = {};
            return empty;
        }
        if left < 0 or right < 0 { throw OutOfMemoryError(); }
        if left > (0x7FFFFFFFFFFFFFFF as isize) - right { throw OutOfMemoryError(); }
        const isize total = left + right;
        if total > __MAX_LENGTH { throw OutOfMemoryError(); }
        if total <= __SSO_CAPACITY {
            char[16] local = [];
            for i in 0..left { local[i] = a.byte_unchecked(i) as char; }
            for i in 0..right { local[left + i] = b.byte_unchecked(i) as char; }
            String value = { owner = null, meta = (total << 2) | __KIND_INLINE,
                             inline_buf = local };
            return value;
        }
        // SAFETY: the fresh buffer is exactly `total` bytes; both sides are copied.
        unsafe {
            char[] buffer = new char[total];
            for i in 0..left { buffer[i] = a.byte_unchecked(i) as char; }
            for i in 0..right { buffer[left + i] = b.byte_unchecked(i) as char; }
            char* pointer = &buffer[0];
            String value = { owner = buffer, meta = (total << 2) | __KIND_HEAP,
                             ext = pointer };
            return value;
        }
    }

    public static bool operator==(String a, String b) {
        if a.length() != b.length() { return false; }
        for i in 0..a.length() {
            if a.byte_unchecked(i) != b.byte_unchecked(i) { return false; }
        }
        return true;
    }

    // Byte-wise unsigned lexicographic order.
    public static bool operator<(String a, String b) {
        const isize shortest = a.length() if a.length() < b.length() else b.length();
        for i in 0..shortest {
            const byte left = a.byte_unchecked(i);
            const byte right = b.byte_unchecked(i);
            if left < right { return true; }
            if left > right { return false; }
        }
        return a.length() < b.length();
    }

    // f-string formatting (compiler lowering targets these; the format spec is parsed by
    // the compiler). `base` is 10, 16, or 8.
    public static String __format_int(long value, int base, bool uppercase, isize width,
                                      bool zero_pad, bool left_align) {
        return String.__format_integer(value as ulong, base, uppercase, width, zero_pad,
                                       left_align, false);
    }

    // Unsigned entry point for f-string interpolation. The integer bits of a value above
    // INT64_MAX are not representable as a `long`, so decimal formatting needs the
    // unsigned conversion; hex and octal are bit-preserving either way.
    public static String __format_uint(ulong value, int base, bool uppercase, isize width,
                                       bool zero_pad, bool left_align) {
        return String.__format_integer(value, base, uppercase, width, zero_pad,
                                       left_align, true);
    }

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
            return String.__from_owned(buffer, actual);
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
            return String.__from_owned(buffer, actual);
        }
    }

    // Pads to `width` with `fill`; align 0 = left, 1 = right, 2 = center.
    public static String __pad(String value, isize width, char fill, int align) {
        if width <= value.length() { return value; }
        // SAFETY: the fresh buffer is exactly `width` bytes; every byte is written below.
        unsafe {
            char[] buffer = new char[width];
            for i in 0..width { buffer[i] = fill; }
            const isize left_over = width - value.length();
            isize offset = 0;
            if align == 1 {
                offset = left_over;
            } else if align == 2 {
                offset = left_over / 2;
            }
            for i in 0..value.length() { buffer[offset + i] = value.byte_unchecked(i) as char; }
            return String.__from_owned(buffer, width);
        }
    }
}
