// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.string.utf8;
use std.unicode;

// std.unicode.normalize — Unicode normalization (NFC / NFD / NFKC / NFKD) and
// quick check. The binary table is generated from Unicode 15.0.0 by
// tools/unicodegen/gen_normalize.py; do not edit normalize.bin by hand.
// Canonical combining classes come from std.unicode (properties.bin).

const auto __NORMALIZE = embed("normalize.bin");

public enum NormalizationForm {
    Nfc,
    Nfd,
    Nfkc,
    Nfkd
}

public enum NormalizationQuickCheck {
    Yes,
    No,
    Maybe
}

private struct DecompTable {
    isize count;
    isize records_base;
    isize pool_base;
}

private struct Decomposition {
    isize length;
    isize offset;
}

private struct Layout {
    DecompTable canonical;
    DecompTable compat;
    isize pair_block;
    isize pair_count;
    isize quick_block;
}

private struct RangeSet {
    isize base;
    isize count;
}

private int __read_u32(isize offset) {
    const int b0 = __NORMALIZE[offset] as int;
    const int b1 = __NORMALIZE[offset + 1] as int;
    const int b2 = __NORMALIZE[offset + 2] as int;
    const int b3 = __NORMALIZE[offset + 3] as int;
    return b0 | (b1 << 8) | (b2 << 16) | (b3 << 24);
}

private DecompTable __decomp_table(isize block_offset) {
    const isize count = __read_u32(block_offset) as isize;
    const isize records_base = block_offset + 4;
    const isize pool_count_offset = records_base + count * 12;
    return DecompTable(count = count, records_base = records_base,
                       pool_base = pool_count_offset + 4);
}

private isize __decomp_block_end(isize block_offset, DecompTable table) {
    const isize pool_count_offset = table.records_base + table.count * 12;
    const isize pool_count = __read_u32(pool_count_offset) as isize;
    return table.pool_base + pool_count * 4;
}

private Layout __layout() {
    const DecompTable canonical = __decomp_table(0);
    const isize compat_block = __decomp_block_end(0, canonical);
    const DecompTable compat = __decomp_table(compat_block);
    const isize pair_block = __decomp_block_end(compat_block, compat);
    const isize pair_count = __read_u32(pair_block) as isize;
    const isize quick_block = pair_block + 4 + pair_count * 12;
    return Layout(canonical = canonical, compat = compat, pair_block = pair_block,
                  pair_count = pair_count, quick_block = quick_block);
}

private Decomposition __find_decomp(DecompTable table, int codepoint) {
    isize lo = 0;
    isize hi = table.count;
    while lo < hi {
        const isize mid = (lo + hi) / 2;
        const isize record = table.records_base + mid * 12;
        const int source = __read_u32(record);
        if source == codepoint {
            return Decomposition(length = __read_u32(record + 8) as isize,
                                 offset = __read_u32(record + 4) as isize);
        }
        if source < codepoint {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return Decomposition(length = 0, offset = 0);
}

private bool __is_hangul_syllable(int codepoint) {
    return codepoint >= 0xAC00 and codepoint <= 0xD7A3;
}

private isize __hangul_decomp_len(int codepoint) {
    if (codepoint - 0xAC00) % 28 == 0 { return 2; }
    return 3;
}

private isize __write_hangul(utf8.Codepoint[] out, isize at, int codepoint) {
    const int s_index = codepoint - 0xAC00;
    out[at] = 0x1100 + s_index / 588;
    out[at + 1] = 0x1161 + (s_index % 588) / 28;
    const int t_index = s_index % 28;
    if t_index != 0 {
        out[at + 2] = 0x11A7 + t_index;
        return 3;
    }
    return 2;
}

private isize __decomp_len(Layout layout, int codepoint, bool compatibility) {
    if __is_hangul_syllable(codepoint) { return __hangul_decomp_len(codepoint); }
    if compatibility {
        const Decomposition full = __find_decomp(layout.compat, codepoint);
        if full.length > 0 { return full.length; }
    }
    const Decomposition canonical = __find_decomp(layout.canonical, codepoint);
    if canonical.length > 0 { return canonical.length; }
    return 1;
}

private isize __decompose_codepoint(Layout layout, int codepoint, bool compatibility,
                                    utf8.Codepoint[] out, isize at) {
    if __is_hangul_syllable(codepoint) {
        return __write_hangul(out, at, codepoint);
    }
    if compatibility {
        const Decomposition full = __find_decomp(layout.compat, codepoint);
        if full.length > 0 {
            const isize source = layout.compat.pool_base + full.offset * 4;
            for i in 0..full.length {
                out[at + i] = __read_u32(source + i * 4);
            }
            return full.length;
        }
    }
    const Decomposition canonical = __find_decomp(layout.canonical, codepoint);
    if canonical.length > 0 {
        const isize source = layout.canonical.pool_base + canonical.offset * 4;
        for i in 0..canonical.length {
            out[at + i] = __read_u32(source + i * 4);
        }
        return canonical.length;
    }
    out[at] = codepoint;
    return 1;
}

// Stable canonical ordering: insertion sort of non-starter runs by combining class.
private void __reorder(utf8.Codepoint[] cps, isize count) {
    isize i = 1;
    while i < count {
        const int cc = combining_class(cps[i]);
        if cc != 0 {
            isize j = i;
            while j > 0 {
                const int prev_cc = combining_class(cps[j - 1]);
                if prev_cc == 0 or prev_cc <= cc { break; }
                const int temp = cps[j - 1];
                cps[j - 1] = cps[j];
                cps[j] = temp;
                j -= 1;
            }
        }
        i += 1;
    }
}

// Returns the canonical composite of `starter` + `second`, or -1 when none exists.
private int __compose_pair(Layout layout, int starter, int second) {
    if starter >= 0x1100 and starter <= 0x1112 and
       second >= 0x1161 and second <= 0x1175 {
        const int l_index = starter - 0x1100;
        const int v_index = second - 0x1161;
        return 0xAC00 + (l_index * 21 + v_index) * 28;
    }
    if starter >= 0xAC00 and starter <= 0xD7A3 and
       (starter - 0xAC00) % 28 == 0 and second >= 0x11A8 and second <= 0x11C2 {
        return starter + (second - 0x11A7);
    }
    isize lo = 0;
    isize hi = layout.pair_count;
    while lo < hi {
        const isize mid = (lo + hi) / 2;
        const isize record = layout.pair_block + 4 + mid * 12;
        const int first = __read_u32(record);
        const int second_key = __read_u32(record + 4);
        if first < starter or (first == starter and second_key < second) {
            lo = mid + 1;
        } else if first == starter and second_key == second {
            return __read_u32(record + 8);
        } else {
            hi = mid;
        }
    }
    return -1;
}

// Canonical composition in place: cps[0..count) are decomposed and reordered.
private isize __compose(Layout layout, utf8.Codepoint[] cps, isize count) {
    if count == 0 { return 0; }
    isize starter_pos = 0;
    int starter = cps[0];
    int last_class = combining_class(starter);
    if last_class != 0 { last_class = 256; }
    isize out_count = 1;
    isize i = 1;
    while i < count {
        const int ch = cps[i];
        const int cc = combining_class(ch);
        const int composite = __compose_pair(layout, starter, ch);
        if composite >= 0 and (last_class < cc or last_class == 0) {
            cps[starter_pos] = composite;
            starter = composite;
        } else {
            if cc == 0 {
                starter_pos = out_count;
                starter = ch;
            }
            cps[out_count] = ch;
            out_count += 1;
            last_class = cc;
        }
        i += 1;
    }
    return out_count;
}

private isize __utf8_width(int codepoint) {
    if codepoint <= 0x7F { return 1; }
    if codepoint <= 0x7FF { return 2; }
    if codepoint <= 0xFFFF { return 3; }
    return 4;
}

private String __normalize_text(const ref String text, NormalizationForm form) {
    const isize length = text.length();
    if length == 0 { return ""; }
    const bool compatibility =
        form == NormalizationForm.Nfkc or form == NormalizationForm.Nfkd;
    const bool composed =
        form == NormalizationForm.Nfc or form == NormalizationForm.Nfkc;
    const Layout layout = __layout();

    isize total = 0;
    isize offset = 0;
    while offset < length {
        Option<utf8.DecodedCodepoint> decoded = utf8.decode_at(text, offset);
        match decoded {
            Some(value): {
                offset += value.width;
                total += __decomp_len(layout, value.codepoint as int, compatibility);
            }
            None: { throw IndexException(); }
        }
    }

    utf8.Codepoint[] cps = new utf8.Codepoint[total];
    offset = 0;
    isize count = 0;
    while offset < length {
        Option<utf8.DecodedCodepoint> decoded = utf8.decode_at(text, offset);
        match decoded {
            Some(value): {
                offset += value.width;
                count += __decompose_codepoint(layout, value.codepoint as int,
                                               compatibility, cps, count);
            }
            None: { throw IndexException(); }
        }
    }

    __reorder(cps, count);
    if composed {
        count = __compose(layout, cps, count);
    }

    isize byte_count = 0;
    for i in 0..count {
        byte_count += __utf8_width(cps[i]);
    }
    byte[] buffer = new byte[byte_count];
    isize at = 0;
    for i in 0..count {
        at += utf8.encode_into(buffer, at, cps[i]);
    }
    return String.__from_owned(buffer, at);
}

private isize __quick_form_offset(Layout layout, NormalizationForm form) {
    int target = 0;
    if form == NormalizationForm.Nfd {
        target = 1;
    } else if form == NormalizationForm.Nfkc {
        target = 2;
    } else if form == NormalizationForm.Nfkd {
        target = 3;
    }
    isize offset = layout.quick_block;
    int index = 0;
    while index < target {
        const isize no_count = __read_u32(offset) as isize;
        offset += 4 + no_count * 8;
        const isize maybe_count = __read_u32(offset) as isize;
        offset += 4 + maybe_count * 8;
        index += 1;
    }
    return offset;
}

private RangeSet __range_set_at(isize offset) {
    return RangeSet(base = offset, count = __read_u32(offset) as isize);
}

private bool __in_ranges(RangeSet set, int codepoint) {
    isize lo = 0;
    isize hi = set.count;
    while lo < hi {
        const isize mid = (lo + hi) / 2;
        const isize record = set.base + 4 + mid * 8;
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

private NormalizationQuickCheck __quick_codepoint(RangeSet no_set, RangeSet maybe_set,
                                                  int codepoint) {
    if __in_ranges(no_set, codepoint) { return NormalizationQuickCheck.No; }
    if __in_ranges(maybe_set, codepoint) { return NormalizationQuickCheck.Maybe; }
    return NormalizationQuickCheck.Yes;
}

private NormalizationQuickCheck __quick_check_text(const ref String text,
                                                   NormalizationForm form) {
    const Layout layout = __layout();
    const isize form_offset = __quick_form_offset(layout, form);
    const RangeSet no_set = __range_set_at(form_offset);
    const RangeSet maybe_set = __range_set_at(form_offset + 4 + no_set.count * 8);
    bool has_no = false;
    bool has_maybe = false;
    isize last_class = 0;
    isize offset = 0;
    const isize length = text.length();
    while offset < length {
        Option<utf8.DecodedCodepoint> decoded = utf8.decode_at(text, offset);
        match decoded {
            Some(value): {
                offset += value.width;
                const int codepoint = value.codepoint as int;
                const NormalizationQuickCheck check =
                    __quick_codepoint(no_set, maybe_set, codepoint);
                if check == NormalizationQuickCheck.No { has_no = true; }
                if check == NormalizationQuickCheck.Maybe { has_maybe = true; }
                const int cc = combining_class(codepoint);
                if cc != 0 and last_class > cc { has_no = true; }
                last_class = cc;
            }
            None: { throw IndexException(); }
        }
    }
    // Scan the whole receiver even after finding No so malformed UTF-8 still throws.
    if has_no { return NormalizationQuickCheck.No; }
    if has_maybe { return NormalizationQuickCheck.Maybe; }
    return NormalizationQuickCheck.Yes;
}

public extend String {
    // Unicode normalization (NFC / NFD / NFKC / NFKD). Malformed UTF-8 in the
    // receiver throws `IndexException`.
    String normalize(NormalizationForm form) const {
        return __normalize_text(this, form);
    }

    // Unicode Quick_Check for `form`: Yes (definitely normalized), No (definitely
    // not), or Maybe (requires a full check; `is_normalized` decides it).
    NormalizationQuickCheck quick_check(NormalizationForm form) const {
        return __quick_check_text(this, form);
    }

    // True when `this` is already in normalization form `form`. Malformed UTF-8
    // throws `IndexException`.
    bool is_normalized(NormalizationForm form) const {
        const NormalizationQuickCheck check = __quick_check_text(this, form);
        if check == NormalizationQuickCheck.Yes { return true; }
        if check == NormalizationQuickCheck.No { return false; }
        return __normalize_text(this, form) == this;
    }
}
