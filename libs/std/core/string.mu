// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use cstd.stdio;
use cstd.stdlib;
use cstd.locale;
use cstd.defs;
use std.hash;
use std.core.fmt;

// std.core.string — the compiler-facing `String` core (S13.4.R02).
//
// String is a `const struct` with library-defined layout. The compiler only relies on
// type identity and the contract methods `__from_static`, `__format_int`,
// `__format_uint`, `__format_float`, `__pad`, and `__message_len`/`__message_data`.
//
// SSO layout (24 bytes, 8-byte aligned):
//   { isize meta; union { byte[16] inline_buf; byte* static_data; StringHeap heap; }; }
//   - meta low 2 bits: kind (0 = inline, 1 = static literal view, 2 = heap owner)
//   - meta >> 2: byte length
//   - inline kind: bytes live in the 16-byte inline_buf
//   - static kind: static_data points at immortal static bytes
//   - heap kind: heap.owner is a shared-class StringBuffer holding the byte[] bytes
//     (atomic ARC in parallel builds); heap.data points into it
// String is an `unsafe union` member: the union has no automatic lifecycle. String
// implements its own copy/move/assignment/destructor hooks and manages the RC owner
// according to `meta` (the String class is the owner of this invariant).

private const isize __SSO_CAPACITY = 16;
private const isize __KIND_MASK = 3;
private const isize __KIND_INLINE = 0;
private const isize __KIND_STATIC = 1;
private const isize __KIND_HEAP = 2;
private const isize __MAX_LENGTH = 0x7FFFFFFFFFFFFFFF as isize >> 2;

// The heap owner is a shared class so String copies/releases use atomic reference
// counting in parallel builds while ordinary `T[]` stays non-atomic RC (S13.4.R01.6,
// S13.4.R02.5). The class owns the byte buffer; only the last handle releases it.
private shared class StringBuffer {
private:
    byte[] bytes;
public:
    StringBuffer(byte[] b) { bytes = move b; }
}

private struct StringHeap {
    StringBuffer owner;
    byte* data;
}

public const struct Utf8Error : IFormattable {
    public const isize byte_offset;

    public String describe() const {
        return f"invalid UTF-8 at byte offset {byte_offset}";
    }

    public String to_string() const {
        return this.describe();
    }
}

public const struct String {
private:
    isize meta;
    unsafe union {
        byte[16] inline_buf;
        byte* static_data;
        StringHeap heap;
    };

    private isize kind() const { return meta & __KIND_MASK; }

    private byte byte_unchecked(isize index) const {
        const isize k = kind();
        if k == __KIND_INLINE {
            // SAFETY: the inline kind keeps its bytes in the union's inline_buf member.
            unsafe { return inline_buf[index]; }
        }
        if k == __KIND_STATIC {
            // SAFETY: the static kind keeps a readable pointer in static_data.
            unsafe { return static_data[index]; }
        }
        // SAFETY: the heap kind keeps a readable pointer in heap.data for length() bytes.
        unsafe { return heap.data[index]; }
    }

    private bool is_boundary(isize offset) const {
        if offset == 0 or offset == length() { return true; }
        const byte value = byte_unchecked(offset);
        return ((value as int) & 0xC0) != 0x80;
    }

public:
    public String() noexcept {
        meta = 0;
    }

    private String(isize meta_value, byte[16] inline_value) {
        meta = meta_value;
        // SAFETY: caller selects the inline representation; inline_buf is the active member.
        unsafe { inline_buf = inline_value; }
    }

    private String(isize meta_value, StringBuffer owner_value, byte* data_value) {
        meta = meta_value;
        // SAFETY: zero the union before selecting the heap member; heap is then active.
        unsafe {
            inline_buf = [];
            heap.owner = owner_value;
            heap.data = data_value;
        }
    }

    private String(isize meta_value, byte* data_value) {
        meta = meta_value;
        // SAFETY: caller selects the static representation; static_data is active.
        unsafe { static_data = data_value; }
    }

    public String(const ref String other) noexcept {
        meta = other.meta;
        // SAFETY: zero the union before selecting the active representation.
        unsafe { inline_buf = []; }
        const isize k = meta & __KIND_MASK;
        if k == __KIND_HEAP {
            // SAFETY: heap is active in both objects; copying the owner retains it.
            unsafe {
                heap.owner = other.heap.owner;
                heap.data = other.heap.data;
            }
        } else if k == __KIND_INLINE {
            // SAFETY: inline is active in both objects.
            unsafe { inline_buf = other.inline_buf; }
        } else {
            // SAFETY: a static view copies an immortal pointer, not ownership.
            unsafe { static_data = other.static_data; }
        }
    }

    public String(move String other) noexcept {
        meta = other.meta;
        // SAFETY: zero the union before selecting the active representation.
        unsafe { inline_buf = []; }
        const isize k = meta & __KIND_MASK;
        if k == __KIND_HEAP {
            // SAFETY: transfer the heap owner and clear the source's owner handle.
            unsafe {
                heap.owner = other.heap.owner;
                heap.data = other.heap.data;
                other.heap.owner = null;
            }
        } else if k == __KIND_INLINE {
            // SAFETY: inline is active in both objects.
            unsafe { inline_buf = other.inline_buf; }
        } else {
            // SAFETY: a static view copies an immortal pointer.
            unsafe { static_data = other.static_data; }
        }
        // SAFETY: moved-from source becomes an empty inline string (no owner).
        unsafe { other.meta = 0; }
    }

    public void operator=(const ref String other) noexcept {
        String copy = other;
        if ((meta & __KIND_MASK) == __KIND_HEAP) {
            // SAFETY: release the current heap owner before replacing the representation.
            unsafe { heap.owner = null; }
        }
        // SAFETY: clear the union bytes so writing a new managed member never releases stale inline/static bytes.
        unsafe { inline_buf = []; }
        meta = copy.meta;
        const isize k = meta & __KIND_MASK;
        if k == __KIND_HEAP {
            // SAFETY: steal the copied owner; clear the temporary so its destructor is a no-op.
            unsafe {
                heap.owner = copy.heap.owner;
                heap.data = copy.heap.data;
                copy.heap.owner = null;
            }
        } else if k == __KIND_INLINE {
            // SAFETY: copy the active inline bytes.
            unsafe { inline_buf = copy.inline_buf; }
        } else {
            // SAFETY: copy the active static pointer.
            unsafe { static_data = copy.static_data; }
        }
        // SAFETY: the temporary copy is cleared before its destructor runs.
        unsafe { copy.meta = 0; }
    }

    public void operator=(move String other) noexcept {
        if (&other == this) { return; }
        if ((meta & __KIND_MASK) == __KIND_HEAP) {
            // SAFETY: release the current heap owner before replacing the representation.
            unsafe { heap.owner = null; }
        }
        // SAFETY: clear the union bytes so writing a new managed member never releases stale inline/static bytes.
        unsafe { inline_buf = []; }
        meta = other.meta;
        const isize k = meta & __KIND_MASK;
        if k == __KIND_HEAP {
            // SAFETY: transfer the heap owner and clear the source's owner.
            unsafe {
                heap.owner = other.heap.owner;
                heap.data = other.heap.data;
                other.heap.owner = null;
            }
        } else if k == __KIND_INLINE {
            // SAFETY: copy the active inline bytes.
            unsafe { inline_buf = other.inline_buf; }
        } else {
            // SAFETY: copy the active static pointer.
            unsafe { static_data = other.static_data; }
        }
        // SAFETY: moved-from source becomes an empty inline string (no owner).
        unsafe { other.meta = 0; }
    }

    ~String() noexcept {
        if ((meta & __KIND_MASK) == __KIND_HEAP) {
            // SAFETY: heap kind owns an active owner handle; assigning null releases it.
            unsafe { heap.owner = null; }
        }
    }

    private static String __make_inline(const byte* bytes, isize count) {
        byte[16] local = [];
        // SAFETY: count <= __SSO_CAPACITY and bytes is readable for count bytes.
        unsafe {
            for i in 0..count { local[i] = bytes[i]; }
        }
        return String((count << 2) | __KIND_INLINE, local);
    }

    private static String __copy_bytes(const byte* bytes, isize count) {
        if count <= 0 { return String(); }
        if count <= __SSO_CAPACITY { return String.__make_inline(bytes, count); }
        // SAFETY: fresh buffer holds count bytes; every byte is copied below.
        unsafe {
            byte[] buffer = new byte[count];
            for i in 0..count { buffer[i] = bytes[i]; }
            byte* pointer = &buffer[0];
            StringBuffer owner = new StringBuffer(move buffer);
            return String((count << 2) | __KIND_HEAP, owner, pointer);
        }
    }

    // Compiler literal contract: static bytes plus a length. Short literals are copied
    // inline; longer ones become an immortal static view.
    /// # Safety
    /// `bytes` must remain readable for `count` bytes for the lifetime of the program.
    public static unsafe String __from_static(const char* bytes, isize count) {
        if count < 0 { throw IndexException(); }
        if count > 0 and bytes == null { throw NullReferenceException(); }
        if count == 0 { return String(); }
        if count > __MAX_LENGTH { throw OutOfMemoryException(); }
        if count <= __SSO_CAPACITY {
            byte* inline_bytes = null;
            // SAFETY: `__from_static` requires `bytes` readable for `count` bytes; only the pointee type changes.
            unsafe { inline_bytes = bytes as byte*; }
            return String.__make_inline(inline_bytes, count);
        }
        byte* pointer = null;
        // SAFETY: `bytes` is readable for the program lifetime by contract; String never writes through it.
        unsafe { pointer = bytes as byte*; }
        return String((count << 2) | __KIND_STATIC, pointer);
    }

    // Library-internal constructor for an owned byte buffer (formatting, builders).
    // Short buffers are copied inline (the passed owner is released by the caller);
    // longer buffers keep the owner.
    public static String __from_owned(byte[] owner, isize count) {
        if count < 0 or count > owner.length() { throw IndexException(); }
        if count == 0 { return String(); }
        if count > __MAX_LENGTH { throw OutOfMemoryException(); }
        if count <= __SSO_CAPACITY {
            byte[16] local = [];
            for i in 0..count { local[i] = owner[i]; }
            return String((count << 2) | __KIND_INLINE, local);
        }
        byte* pointer = null;
        // SAFETY: `owner` has at least `count` bytes and is stored in the result.
        unsafe { pointer = &owner[0]; }
        StringBuffer owner_ref = new StringBuffer(move owner);
        return String((count << 2) | __KIND_HEAP, owner_ref, pointer);
    }

    private static String __from_bytes_raw(const byte[] bytes) {
        const isize count = bytes.length();
        if count == 0 { return String(); }
        if count > __MAX_LENGTH { throw OutOfMemoryException(); }
        if count <= __SSO_CAPACITY {
            byte[16] local = [];
            for i in 0..count { local[i] = bytes[i]; }
            return String((count << 2) | __KIND_INLINE, local);
        }
        // SAFETY: the fresh buffer is exactly `bytes.length()` bytes; every byte is copied.
        unsafe {
            byte[] buffer = new byte[count];
            for i in 0..count { buffer[i] = bytes[i]; }
            byte* pointer = &buffer[0];
            StringBuffer owner = new StringBuffer(move buffer);
            return String((count << 2) | __KIND_HEAP, owner, pointer);
        }
    }

    // First byte offset of an invalid UTF-8 sequence, or -1 when the bytes are valid.
    private static isize __invalid_utf8_offset(const byte[] bytes) {
        const isize len = bytes.length();
        isize offset = 0;
        while offset < len {
            const int lead = bytes[offset] as int;
            if lead < 0x80 {
                offset += 1;
                continue;
            }
            isize width = 0;
            if lead >= 0xC2 and lead <= 0xDF {
                width = 2;
            } else if lead >= 0xE0 and lead <= 0xEF {
                width = 3;
            } else if lead >= 0xF0 and lead <= 0xF4 {
                width = 4;
            } else {
                return offset;
            }
            if offset > len - width { return offset; }
            const int second = bytes[offset + 1] as int;
            if second < 0x80 or second > 0xBF { return offset; }
            if lead == 0xE0 and second < 0xA0 { return offset; }
            if lead == 0xED and second > 0x9F { return offset; }
            if lead == 0xF0 and second < 0x90 { return offset; }
            if lead == 0xF4 and second > 0x8F { return offset; }
            if width >= 3 {
                const int third = bytes[offset + 2] as int;
                if third < 0x80 or third > 0xBF { return offset; }
            }
            if width == 4 {
                const int fourth = bytes[offset + 3] as int;
                if fourth < 0x80 or fourth > 0xBF { return offset; }
            }
            offset += width;
        }
        return -1;
    }

    // Validated constructor: copies bytes into a String (SSO when short); returns
    // Err(Utf8Error.byte_offset) at the first invalid UTF-8 byte offset.
    public static Result<String, Utf8Error> from_bytes(const byte[] bytes) {
        const isize invalid = String.__invalid_utf8_offset(bytes);
        if invalid >= 0 { return Err(Utf8Error(byte_offset = invalid)); }
        return Ok(String.__from_bytes_raw(bytes));
    }

    // Formatting contract for NUL-terminated C strings. The caller must guarantee that
    // `pointer` is readable through its first NUL byte. Null reads as the literal "null";
    // valid UTF-8 is copied unchanged and each ill-formed byte becomes U+FFFD.
    public static String __from_cstr(const char* pointer) {
        if pointer == null { return "null"; }
        isize count = 0;
        // SAFETY: callers pass a readable NUL-terminated C string.
        unsafe {
            while pointer[count] != (0 as char) { count += 1; }
        }
        byte[] raw = new byte[count];
        // SAFETY: the scan above established that `count` bytes are readable.
        unsafe {
            for i in 0..count { raw[i] = pointer[i] as byte; }
        }
        if String.__invalid_utf8_offset(raw) < 0 { return String.__from_bytes_raw(raw); }
        if count > (0x7FFFFFFFFFFFFFFF as isize) / 3 { throw OutOfMemoryException(); }
        byte[] expanded = new byte[count * 3];
        isize source = 0;
        isize out = 0;
        while source < count {
            const int lead = raw[source] as int;
            isize width = 0;
            if lead < 0x80 {
                width = 1;
            } else if lead >= 0xC2 and lead <= 0xDF {
                width = 2;
            } else if lead >= 0xE0 and lead <= 0xEF {
                width = 3;
            } else if lead >= 0xF0 and lead <= 0xF4 {
                width = 4;
            }
            bool valid = width > 0 and source <= count - width;
            if valid and width >= 2 {
                const int second = raw[source + 1] as int;
                valid = second >= 0x80 and second <= 0xBF;
                if valid and lead == 0xE0 and second < 0xA0 { valid = false; }
                if valid and lead == 0xED and second > 0x9F { valid = false; }
                if valid and lead == 0xF0 and second < 0x90 { valid = false; }
                if valid and lead == 0xF4 and second > 0x8F { valid = false; }
            }
            if valid and width >= 3 {
                const int third = raw[source + 2] as int;
                valid = third >= 0x80 and third <= 0xBF;
            }
            if valid and width == 4 {
                const int fourth = raw[source + 3] as int;
                valid = fourth >= 0x80 and fourth <= 0xBF;
            }
            if valid {
                for j in 0..width {
                    expanded[out] = raw[source + j];
                    out += 1;
                }
                source += width;
            } else {
                expanded[out] = 0xEF as byte;
                expanded[out + 1] = 0xBF as byte;
                expanded[out + 2] = 0xBD as byte;
                out += 3;
                source += 1;
            }
        }
        byte[] result = new byte[out];
        for i in 0..out { result[i] = expanded[i]; }
        return String.__from_bytes_raw(result);
    }

    /// # Safety
    /// `bytes` is not validated as UTF-8; every Unicode/UTF-8 operation requires the caller
    /// to guarantee valid UTF-8.
    public static unsafe String from_bytes_unchecked(const byte[] bytes) {
        return String.__from_bytes_raw(bytes);
    }

    public isize length() const { return meta >> 2; }

    // Compiler-facing message contract used by the uncaught-exception reporter; keeps the
    // compiler independent of String's layout. `__message_data` never allocates.
    public isize __message_len() const { return meta >> 2; }

    /// # Safety
    /// The returned pointer is valid while this String is alive and must only be read.
    public unsafe char* __message_data() const {
        const isize k = kind();
        if k == __KIND_INLINE {
            // SAFETY: inline_buf lives inside this String for the call; the contract is read-only.
            unsafe { return (&inline_buf[0]) as char*; }
        }
        if k == __KIND_STATIC {
            // SAFETY: static views store an immortal readable pointer.
            unsafe { return static_data as char*; }
        }
        // SAFETY: heap views store a readable data pointer inside the owned buffer.
        unsafe { return heap.data as char*; }
    }

    /// # Safety
    /// The returned pointer is valid while this String is alive and must only be read.
    public unsafe byte* __bytes_data() const {
        const isize k = kind();
        if k == __KIND_INLINE {
            // SAFETY: inline_buf lives inside this String for the call; the contract is read-only.
            unsafe { return (&inline_buf[0]) as byte*; }
        }
        if k == __KIND_STATIC {
            // SAFETY: static views store an immortal readable pointer.
            unsafe { return static_data; }
        }
        // SAFETY: heap views store a readable data pointer inside the owned buffer.
        unsafe { return heap.data; }
    }

    public bool is_empty() const { return length() == 0; }

    // Identity text view (IFormattable witness): copies the value so heap/static backing is
    // shared and inline bytes are copied.
    public String to_string() const {
        return substr(0, length());
    }

    // Checked byte access (S13.4.R02.11): out of range throws `IndexException`.
    public byte operator[](isize index) const {
        if index < 0 or index >= length() { throw IndexException(); }
        return byte_unchecked(index);
    }

    /// # Safety
    /// The caller must guarantee `0 <= index < length()`.
    public unsafe byte at(isize index) const {
        return byte_unchecked(index);
    }

    // Byte substring view. Heap/static backing is shared O(1); inline backing is copied
    // (and becomes inline again when it fits). The byte range must be in bounds and
    // both ends must lie on UTF-8 character boundaries; otherwise `IndexException`.
    public String substr(isize offset, isize count) const {
        const isize len = length();
        if offset < 0 or count < 0 or offset > len or count > len - offset {
            throw IndexException();
        }
        const isize end = offset + count;
        if not is_boundary(offset) or not is_boundary(end) { throw IndexException(); }
        if count == 0 { return String(); }
        const isize k = kind();
        if k == __KIND_INLINE {
            // SAFETY: offset + count <= length(), so the inline slice is readable.
            unsafe { return String.__copy_bytes(&inline_buf[offset], count); }
        }
        if k == __KIND_STATIC {
            byte* view = null;
            // SAFETY: static views store an immortal readable pointer.
            unsafe { view = static_data; }
            if offset > 0 {
                // SAFETY: offset < length(), so the offset stays inside the static bytes.
                unsafe { view = static_data + offset; }
            }
            return String((count << 2) | __KIND_STATIC, view);
        }
        // SAFETY: heap views store an owned readable buffer and a data pointer inside it.
        unsafe {
            StringBuffer shared_owner = heap.owner;
            byte* view = heap.data + offset;
            return String((count << 2) | __KIND_HEAP, shared_owner, view);
        }
    }

    public static String operator+(String a, String b) {
        const isize left = a.length();
        const isize right = b.length();
        if left == 0 and right == 0 { return String(); }
        if left < 0 or right < 0 { throw OutOfMemoryException(); }
        if left > (0x7FFFFFFFFFFFFFFF as isize) - right { throw OutOfMemoryException(); }
        const isize total = left + right;
        if total > __MAX_LENGTH { throw OutOfMemoryException(); }
        if total <= __SSO_CAPACITY {
            byte[16] local = [];
            for i in 0..left { local[i] = a.byte_unchecked(i); }
            for i in 0..right { local[left + i] = b.byte_unchecked(i); }
            return String((total << 2) | __KIND_INLINE, local);
        }
        // SAFETY: the fresh buffer is exactly `total` bytes; both sides are copied.
        unsafe {
            byte[] buffer = new byte[total];
            for i in 0..left { buffer[i] = a.byte_unchecked(i); }
            for i in 0..right { buffer[left + i] = b.byte_unchecked(i); }
            byte* pointer = &buffer[0];
            StringBuffer owner = new StringBuffer(move buffer);
            return String((total << 2) | __KIND_HEAP, owner, pointer);
        }
    }

    // IEqual protocol member (compiler intrinsic conformance): same as content equality.
    public bool equals(const ref String other) const {
        const isize count = length();
        if count != other.length() { return false; }
        isize i = 0;
        while i < count {
            if byte_unchecked(i) != other.byte_unchecked(i) { return false; }
            i += 1;
        }
        return true;
    }

    // IHash protocol member (compiler intrinsic conformance): length prefix + UTF-8 bytes.
    public void hash(ref Hasher state) const {
        const isize count = length();
        state.write_isize(count);
        isize i = 0;
        while i < count {
            state.write_byte(byte_unchecked(i));
            i += 1;
        }
    }

    public static bool operator==(String a, String b) {
        return a.equals(b);
    }

    // Byte-wise unsigned lexicographic order.
    public static bool operator<(String a, String b) {
        const isize shortest = if a.length() < b.length() { a.length() } else { b.length() };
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
        if base != 8 and base != 10 and base != 16 { throw InvalidOperationException(); }
        if width > (0x7FFFFFFF - 64) { throw OutOfMemoryException(); }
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
            byte[] buffer = new byte[size];
            int written = 0;
            if is_unsigned {
                written = snprintf((&buffer[0]) as char*, size as usize,
                                   &format_buffer[0], bits);
            } else {
                written = snprintf((&buffer[0]) as char*, size as usize,
                                   &format_buffer[0], bits as long);
            }
            isize actual = written;
            if actual < 0 { actual = 0; }
            if actual >= size { actual = size - 1; }
            return String.__from_owned(buffer, actual);
        }
    }

    // `format` is 'f', 'e', or 'g'. Precision -1 with 'g' selects the shortest
    // round-trippable representation; other -1 formats keep the C printf default.
    public static String __format_float(double value, char format, int precision,
                                        isize width, bool zero_pad, bool left_align) {
        return String.__format_float_impl(value, format, precision, width, zero_pad,
                                          left_align, false);
    }

    public static String __format_float32(double value, char format, int precision,
                                          isize width, bool zero_pad, bool left_align) {
        return String.__format_float_impl(value, format, precision, width, zero_pad,
                                          left_align, true);
    }

    // snprintf emits the process LC_NUMERIC decimal separator; the format contract always
    // uses '.'. Rewrite the (possibly multi-byte) separator to a single '.' in place and
    // return the resulting length.
    private static isize __normalize_decimal_separator(byte[] buffer, isize length) {
        // SAFETY: buffer has at least length bytes; localeconv returns static strings.
        unsafe {
            lconv* conv = localeconv();
            if conv == null or conv->decimal_point == null { return length; }
            const char* separator = conv->decimal_point;
            if separator[0] == 0 or (separator[0] as int) == 46 { return length; }
            isize separator_length = 0;
            while separator[separator_length] != 0 { separator_length += 1; }
            if separator_length > length { return length; }
            for i in 0..(length - separator_length + 1) {
                bool matched = true;
                for k in 0..separator_length {
                    if buffer[i + k] != (separator[k] as byte) {
                        matched = false;
                        break;
                    }
                }
                if not matched { continue; }
                buffer[i] = 46 as byte;
                const isize shift = separator_length - 1;
                if shift > 0 {
                    for j in (i + 1)..(length - shift) {
                        buffer[j] = buffer[j + shift];
                    }
                }
                const isize result = length - shift;
                buffer[result] = 0;
                return result;
            }
            return length;
        }
    }

    // PERF: 0.1 float formatting core delegates shortest/fixed conversion to snprintf and
    // verifies round-trip with strtod; replace with Ryu once bench/contract work justifies it.
    private static String __format_float_impl(double value, char format, int precision,
                                              isize width, bool zero_pad,
                                              bool left_align, bool single) {
        if format != 'f' and format != 'F' and format != 'e' and format != 'E' and
           format != 'g' and format != 'G' {
            throw InvalidOperationException();
        }
        if precision < -1 { throw InvalidOperationException(); }
        if width > (0x7FFFFFFF - 1024) or precision > 0x7FFFFFFF - 1024 {
            throw OutOfMemoryException();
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
            const int prefix_end = at;
            const bool shortest = precision == -1 and (format == 'g' or format == 'G');
            if shortest {
                isize size = width + 64;
                if size < 64 { size = 64; }
                int max_precision = 17;
                if single { max_precision = 9; }
                int digits_wanted = 1;
                while digits_wanted <= max_precision {
                    int pos = prefix_end;
                    format_buffer[pos] = 46 as char;  // '.'
                    pos += 1;
                    if digits_wanted >= 10 {
                        format_buffer[pos] = 49 as char;  // '1'
                        pos += 1;
                        format_buffer[pos] = (48 + (digits_wanted - 10) as int) as char;
                        pos += 1;
                    } else {
                        format_buffer[pos] = (48 + digits_wanted) as char;
                        pos += 1;
                    }
                    format_buffer[pos] = format;
                    pos += 1;
                    format_buffer[pos] = 0 as char;
                    byte[] buffer = new byte[size];
                    int written = snprintf((&buffer[0]) as char*, size as usize,
                                           &format_buffer[0], value);
                    isize actual = written;
                    if actual < 0 { actual = 0; }
                    if actual >= size { actual = size - 1; }
                    char* end_ptr = null;
                    double parsed = strtod((&buffer[0]) as char*, &end_ptr);
                    bool matches = parsed == value;
                    if single { matches = (parsed as float) == (value as float); }
                    if matches or digits_wanted == max_precision {
                        const isize normalized =
                            String.__normalize_decimal_separator(buffer, actual);
                        return String.__from_owned(buffer, normalized);
                    }
                    digits_wanted += 1;
                }
            }
            int pos = prefix_end;
            if precision >= 0 {
                format_buffer[pos] = 46 as char;  // '.'
                pos += 1;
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
                    format_buffer[pos] = digits[digit_count];
                    pos += 1;
                }
            }
            format_buffer[pos] = format;
            pos += 1;
            format_buffer[pos] = 0 as char;

            isize extra = 0;
            if precision > 0 { extra = precision; }
            isize size = width + extra + 512;
            byte[] buffer = new byte[size];
            int written = snprintf((&buffer[0]) as char*, size as usize,
                                   &format_buffer[0], value);
            isize actual = written;
            if actual < 0 { actual = 0; }
            if actual >= size { actual = size - 1; }
            const isize normalized =
                String.__normalize_decimal_separator(buffer, actual);
            return String.__from_owned(buffer, normalized);
        }
        return "";
    }

    // Pads to `width` display columns (Unicode code points, so multi-byte text aligns by
    // character) with `fill`; align 0 = left, 1 = right, 2 = center.
    public static String __pad(String value, isize width, char fill, int align) {
        if align < 0 or align > 2 { throw InvalidOperationException(); }
        isize columns = 0;
        for i in 0..value.length() {
            if value.is_boundary(i) { columns += 1; }
        }
        if width <= columns { return value; }
        // SAFETY: the fresh buffer is exactly `size` bytes and every byte is written below.
        unsafe {
            const isize size = width - columns + value.length();
            byte[] buffer = new byte[size];
            for i in 0..size { buffer[i] = fill as byte; }
            const isize left_over = width - columns;
            isize offset = 0;
            if align == 1 {
                offset = left_over;
            } else if align == 2 {
                offset = left_over / 2;
            }
            for i in 0..value.length() { buffer[offset + i] = value.byte_unchecked(i); }
            return String.__from_owned(buffer, size);
        }
    }
}
