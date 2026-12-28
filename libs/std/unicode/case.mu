// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.string.utf8;

// std.unicode.case — full case mapping and case folding (locale-independent).
// The binary table is generated from Unicode 15.0.0 by
// tools/unicodegen/gen_case.py; do not edit case.bin by hand.

const auto __CASE_DATA = embed("case.bin");

private const int __SIMPLE_LOWER = 0;
private const int __SIMPLE_UPPER = 1;
private const int __SIMPLE_TITLE = 2;
private const int __SIMPLE_FOLD = 3;
private const int __FULL_LOWER = 0;
private const int __FULL_UPPER = 1;
private const int __FULL_TITLE = 2;
private const int __FULL_FOLD = 3;
private const int __RANGE_CASED = 0;
private const int __RANGE_IGNORABLE = 1;

private struct FullMapping {
    int length;
    int first;
    int second;
    int third;
}

private int __checked(utf8.Codepoint codepoint) {
    const int value = codepoint as int;
    if value < 0 or value > 0x10FFFF { throw InvalidOperationException(); }
    return value;
}

private int __read_u32(isize offset) {
    const int b0 = __CASE_DATA[offset] as int;
    const int b1 = __CASE_DATA[offset + 1] as int;
    const int b2 = __CASE_DATA[offset + 2] as int;
    const int b3 = __CASE_DATA[offset + 3] as int;
    return b0 | (b1 << 8) | (b2 << 16) | (b3 << 24);
}

// Count field of the simple-mapping table `kind` (records are 8 bytes each).
private isize __simple_base(int kind) {
    isize offset = 0;
    for i in 0..kind {
        const isize count = __read_u32(offset) as isize;
        offset += 4 + count * 8;
    }
    return offset;
}

// Count field of the full-mapping table `kind` (records are 17 bytes each).
private isize __full_base(int kind) {
    isize offset = 0;
    for i in 0..4 {
        const isize simple_count = __read_u32(offset) as isize;
        offset += 4 + simple_count * 8;
    }
    for i in 0..kind {
        const isize full_count = __read_u32(offset) as isize;
        offset += 4 + full_count * 17;
    }
    return offset;
}

// Count field of the inclusive property range table `kind` (records 8 bytes each).
private isize __range_base(int kind) {
    isize offset = 0;
    for i in 0..4 {
        const isize simple_count = __read_u32(offset) as isize;
        offset += 4 + simple_count * 8;
    }
    for i in 0..4 {
        const isize full_count = __read_u32(offset) as isize;
        offset += 4 + full_count * 17;
    }
    for i in 0..kind {
        const isize range_count = __read_u32(offset) as isize;
        offset += 4 + range_count * 8;
    }
    return offset;
}

private int __lookup_simple(isize base, int codepoint) {
    const isize count = __read_u32(base) as isize;
    isize lo = 0;
    isize hi = count;
    while lo < hi {
        const isize mid = (lo + hi) / 2;
        const isize record = base + 4 + mid * 8;
        const int source = __read_u32(record);
        if source == codepoint { return __read_u32(record + 4); }
        if source < codepoint {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return codepoint;
}

private FullMapping __lookup_full(isize base, int codepoint) {
    const isize count = __read_u32(base) as isize;
    isize lo = 0;
    isize hi = count;
    while lo < hi {
        const isize mid = (lo + hi) / 2;
        const isize record = base + 4 + mid * 17;
        const int source = __read_u32(record);
        if source == codepoint {
            return FullMapping(length = __CASE_DATA[record + 4] as int,
                               first = __read_u32(record + 5),
                               second = __read_u32(record + 9),
                               third = __read_u32(record + 13));
        }
        if source < codepoint {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return FullMapping(length = 1, first = codepoint, second = 0, third = 0);
}

private bool __in_ranges(isize base, int codepoint) {
    const isize count = __read_u32(base) as isize;
    isize lo = 0;
    isize hi = count;
    while lo < hi {
        const isize mid = (lo + hi) / 2;
        const isize record = base + 4 + mid * 8;
        const int start = __read_u32(record);
        const int end = __read_u32(record + 4);
        if codepoint < start {
            hi = mid;
        } else if codepoint > end {
            lo = mid + 1;
        } else {
            return true;
        }
    }
    return false;
}

private isize __utf8_width(int codepoint) {
    if codepoint <= 0x7F { return 1; }
    if codepoint <= 0x7FF { return 2; }
    if codepoint <= 0xFFFF { return 3; }
    return 4;
}

private isize __mapping_width(FullMapping mapping) {
    isize width = __utf8_width(mapping.first);
    if mapping.length >= 2 { width += __utf8_width(mapping.second); }
    if mapping.length >= 3 { width += __utf8_width(mapping.third); }
    return width;
}

private isize __encode_mapping(byte[] buffer, isize at, FullMapping mapping) {
    isize written = utf8.encode_into(buffer, at, mapping.first);
    if mapping.length >= 2 {
        written += utf8.encode_into(buffer, at + written, mapping.second);
    }
    if mapping.length >= 3 {
        written += utf8.encode_into(buffer, at + written, mapping.third);
    }
    return written;
}

private bool __followed_by_cased(const ref String text, isize offset, isize cased_base,
                                 isize ignorable_base) {
    const isize length = text.length();
    isize at = offset;
    while at < length {
        Option<utf8.DecodedCodepoint> decoded = utf8.decode_at(text, at);
        match decoded {
            Some(value): {
                at += value.width;
                const int codepoint = value.codepoint as int;
                if __in_ranges(ignorable_base, codepoint) { continue; }
                return __in_ranges(cased_base, codepoint);
            }
            None: { throw IndexException(); }
        }
    }
    return false;
}

// Simple lowercase mapping (single scalar; U+0130 maps to 'i', not "i"+U+0307).
public utf8.Codepoint to_lowercase(utf8.Codepoint codepoint) {
    const int value = __checked(codepoint);
    return __lookup_simple(__simple_base(__SIMPLE_LOWER), value);
}

// Simple uppercase mapping (single scalar; e.g. U+1F80 maps to U+1F88).
public utf8.Codepoint to_uppercase(utf8.Codepoint codepoint) {
    const int value = __checked(codepoint);
    return __lookup_simple(__simple_base(__SIMPLE_UPPER), value);
}

// Simple titlecase mapping (single scalar).
public utf8.Codepoint to_titlecase(utf8.Codepoint codepoint) {
    const int value = __checked(codepoint);
    return __lookup_simple(__simple_base(__SIMPLE_TITLE), value);
}

// Simple case folding (statuses C and S; e.g. U+1E9E folds to U+00DF).
public utf8.Codepoint case_fold(utf8.Codepoint codepoint) {
    const int value = __checked(codepoint);
    return __lookup_simple(__simple_base(__SIMPLE_FOLD), value);
}

private String __map_full(const ref String text, isize base) {
    const isize length = text.length();
    if length == 0 { return ""; }
    isize total = 0;
    isize offset = 0;
    while offset < length {
        Option<utf8.DecodedCodepoint> decoded = utf8.decode_at(text, offset);
        match decoded {
            Some(value): {
                offset += value.width;
                const FullMapping mapping =
                    __lookup_full(base, value.codepoint as int);
                total += __mapping_width(mapping);
            }
            None: { throw IndexException(); }
        }
    }
    byte[] buffer = new byte[total];
    offset = 0;
    isize at = 0;
    while offset < length {
        Option<utf8.DecodedCodepoint> decoded = utf8.decode_at(text, offset);
        match decoded {
            Some(value): {
                offset += value.width;
                const FullMapping mapping =
                    __lookup_full(base, value.codepoint as int);
                at += __encode_mapping(buffer, at, mapping);
            }
            None: { throw IndexException(); }
        }
    }
    return String.__from_owned(buffer, at);
}

public extend String {
    // Unicode default full lowercase mapping, including SpecialCasing expansions
    // (e.g. U+0130 -> "i" + U+0307) and the Final_Sigma context rule.
    String to_lower() const {
        const isize length = this.length();
        if length == 0 { return ""; }
        const isize full_base = __full_base(__FULL_LOWER);
        const isize cased_base = __range_base(__RANGE_CASED);
        const isize ignorable_base = __range_base(__RANGE_IGNORABLE);

        isize total = 0;
        isize offset = 0;
        bool prev_cased = false;
        while offset < length {
            Option<utf8.DecodedCodepoint> decoded = utf8.decode_at(this, offset);
            match decoded {
                Some(value): {
                    const int codepoint = value.codepoint as int;
                    const isize after = offset + value.width;
                    if codepoint == 0x03A3 {
                        const bool is_final = prev_cased and
                            not __followed_by_cased(this, after, cased_base, ignorable_base);
                        const int final_sigma = if is_final { 0x03C2 } else { 0x03C3 };
                        total += __utf8_width(final_sigma);
                    } else {
                        total += __mapping_width(__lookup_full(full_base, codepoint));
                    }
                    if not __in_ranges(ignorable_base, codepoint) {
                        prev_cased = __in_ranges(cased_base, codepoint);
                    }
                    offset = after;
                }
                None: { throw IndexException(); }
            }
        }

        byte[] buffer = new byte[total];
        offset = 0;
        isize at = 0;
        prev_cased = false;
        while offset < length {
            Option<utf8.DecodedCodepoint> decoded = utf8.decode_at(this, offset);
            match decoded {
                Some(value): {
                    const int codepoint = value.codepoint as int;
                    const isize after = offset + value.width;
                    if codepoint == 0x03A3 {
                        const bool is_final = prev_cased and
                            not __followed_by_cased(this, after, cased_base, ignorable_base);
                        const int final_sigma = if is_final { 0x03C2 } else { 0x03C3 };
                        at += utf8.encode_into(buffer, at, final_sigma);
                    } else {
                        at += __encode_mapping(buffer, at,
                                               __lookup_full(full_base, codepoint));
                    }
                    if not __in_ranges(ignorable_base, codepoint) {
                        prev_cased = __in_ranges(cased_base, codepoint);
                    }
                    offset = after;
                }
                None: { throw IndexException(); }
            }
        }
        return String.__from_owned(buffer, at);
    }

    // Unicode default full uppercase mapping (locale-independent).
    String to_upper() const {
        return __map_full(this, __full_base(__FULL_UPPER));
    }

    // Per-codepoint full titlecase mapping (Unicode default; no word segmentation).
    String to_title() const {
        return __map_full(this, __full_base(__FULL_TITLE));
    }

    // Full case folding (statuses C and F; locale-independent, no Turkic rules).
    String case_fold() const {
        return __map_full(this, __full_base(__FULL_FOLD));
    }
}
