// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.string.utf8;
use std.unicode;
use std.unicode.case;

// std.locale — explicit locale identifiers, fallback, and locale-sensitive
// text operations. No operation reads or mutates process-global locale state;
// locale-aware behavior applies only through an explicit Locale value.

const auto __LOCALE_CASE = embed("locale/case.bin");

public const struct LocaleParseError : IFormattable {
    // Byte offset of the first invalid subtag or character.
    public const isize byte_offset;

    public String describe() const {
        return f"invalid locale tag at byte offset {byte_offset}";
    }

    public String to_string() const {
        return this.describe();
    }
}

private int __read_u32(isize offset) {
    const int b0 = __LOCALE_CASE[offset] as int;
    const int b1 = __LOCALE_CASE[offset + 1] as int;
    const int b2 = __LOCALE_CASE[offset + 2] as int;
    const int b3 = __LOCALE_CASE[offset + 3] as int;
    return b0 | (b1 << 8) | (b2 << 16) | (b3 << 24);
}

private bool __is_soft_dotted(int codepoint) {
    isize lo = 0;
    isize hi = __read_u32(0) as isize;
    while lo < hi {
        const isize mid = (lo + hi) / 2;
        const isize record = 4 + mid * 8;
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

private bool __is_alpha(byte value) {
    const int raw = value as int;
    return (raw >= 65 and raw <= 90) or (raw >= 97 and raw <= 122);
}

private bool __is_digit(byte value) {
    const int raw = value as int;
    return raw >= 48 and raw <= 57;
}

private bool __all_alpha(const ref String text, isize start, isize count) {
    for i in 0..count {
        if not __is_alpha(text[start + i]) { return false; }
    }
    return true;
}

private bool __all_digit(const ref String text, isize start, isize count) {
    for i in 0..count {
        if not __is_digit(text[start + i]) { return false; }
    }
    return true;
}

private isize __find_dash(const ref String text, isize from) {
    isize at = from;
    while at < text.length() {
        if (text[at] as int) == 45 { return at; }
        at += 1;
    }
    return -1;
}

// mode: 0 = lowercase, 1 = Titlecase, 2 = uppercase (ASCII only; callers validate).
private String __canonical_subtag(const ref String text, isize start, isize count,
                                  int mode) {
    if count == 0 { return String(); }
    byte[] bytes = new byte[count];
    for i in 0..count {
        int value = text[start + i] as int;
        if mode == 0 {
            if value >= 65 and value <= 90 { value += 32; }
        } else if mode == 1 {
            if i == 0 {
                if value >= 97 and value <= 122 { value -= 32; }
            } else {
                if value >= 65 and value <= 90 { value += 32; }
            }
        } else {
            if value >= 97 and value <= 122 { value -= 32; }
        }
        bytes[i] = value as byte;
    }
    return String.__from_owned(bytes, count);
}

public struct Locale {
private:
    String tag_value;
    String language_value;
    String script_value;
    String region_value;

    private Locale(String tag, String language, String script, String region) :
        tag_value(tag), language_value(language), script_value(script),
        region_value(region) { }

    private static Locale compose(String language, String script, String region) {
        String canonical = language;
        if script != "" { canonical = canonical + "-" + script; }
        if region != "" { canonical = canonical + "-" + region; }
        return Locale(canonical, language, script, region);
    }

public:
    // The invariant/root locale (`und`): no locale-specific rules apply.
    public static Locale invariant() {
        return Locale("und", "und", "", "");
    }

    // Parse a BCP 47 subset: language, optional script, optional region.
    // Language is 2-3 ASCII letters (or `und` alone); script is 4 ASCII letters;
    // region is 2 ASCII letters or 3 digits. Extensions and variants are rejected.
    public static Result<Locale, LocaleParseError> parse(String tag) {
        const isize total = tag.length();
        if total == 0 { return Err(LocaleParseError(byte_offset = 0)); }
        const isize first_dash = __find_dash(tag, 0);
        const isize lang_end = if first_dash < 0 { total } else { first_dash };
        if lang_end < 2 or lang_end > 3 or not __all_alpha(tag, 0, lang_end) {
            return Err(LocaleParseError(byte_offset = 0));
        }
        const String language = __canonical_subtag(tag, 0, lang_end, 0);
        if language == "und" {
            if first_dash >= 0 {
                return Err(LocaleParseError(byte_offset = lang_end + 1));
            }
            return Ok(Locale.invariant());
        }
        String script = "";
        String region = "";
        if first_dash >= 0 {
            const isize seg_start = first_dash + 1;
            if seg_start >= total {
                return Err(LocaleParseError(byte_offset = first_dash));
            }
            const isize second_dash = __find_dash(tag, seg_start);
            const isize seg_end = if second_dash < 0 { total } else { second_dash };
            const isize seg_len = seg_end - seg_start;
            bool has_script = false;
            if seg_len == 4 and __all_alpha(tag, seg_start, seg_len) {
                script = __canonical_subtag(tag, seg_start, seg_len, 1);
                has_script = true;
            } else if (seg_len == 2 and __all_alpha(tag, seg_start, seg_len)) or
                      (seg_len == 3 and __all_digit(tag, seg_start, seg_len)) {
                region = __canonical_subtag(tag, seg_start, seg_len, 2);
            } else {
                return Err(LocaleParseError(byte_offset = seg_start));
            }
            if second_dash >= 0 {
                if not has_script {
                    return Err(LocaleParseError(byte_offset = second_dash + 1));
                }
                const isize region_start = second_dash + 1;
                if region_start >= total {
                    return Err(LocaleParseError(byte_offset = region_start));
                }
                const isize third_dash = __find_dash(tag, region_start);
                if third_dash >= 0 {
                    return Err(LocaleParseError(byte_offset = third_dash + 1));
                }
                const isize region_len = total - region_start;
                if not ((region_len == 2 and __all_alpha(tag, region_start, region_len)) or
                        (region_len == 3 and __all_digit(tag, region_start, region_len))) {
                    return Err(LocaleParseError(byte_offset = region_start));
                }
                region = __canonical_subtag(tag, region_start, region_len, 2);
            }
        }
        return Ok(Locale.compose(language, script, region));
    }

    public String tag() const {
        return tag_value;
    }

    public String language() const {
        return language_value;
    }

    public String script() const {
        return script_value;
    }

    public String region() const {
        return region_value;
    }

    public bool is_invariant() const {
        return language_value == "und";
    }

    // Parent in the lookup fallback chain: region is dropped first, then script,
    // then the language-level locale falls back to `und`/invariant.
    public Option<Locale> parent() const {
        if this.is_invariant() { return None; }
        if region_value != "" {
            return Some(Locale.compose(language_value, script_value, ""));
        }
        if script_value != "" {
            return Some(Locale.compose(language_value, "", ""));
        }
        return Some(Locale.invariant());
    }

    // Locale-sensitive full lowercase mapping. Generic locales use the Unicode
    // default mapping; `tr`/`az` apply Turkic I/İ/ı/i rules and `lt` applies the
    // Lithuanian More_Above and I-with-dot rules. Malformed UTF-8 throws `IndexException`.
    public String to_lower(String text) const {
        if language_value == "tr" or language_value == "az" {
            return __turkic_lower(text);
        }
        if language_value == "lt" {
            return __lithuanian_lower(text);
        }
        return text.to_lower();
    }

    // Locale-sensitive full uppercase mapping (see `to_lower`).
    public String to_upper(String text) const {
        if language_value == "tr" or language_value == "az" {
            return __turkic_upper_title(text, false);
        }
        if language_value == "lt" {
            return __lithuanian_upper_title(text, false);
        }
        return text.to_upper();
    }

    // Locale-sensitive full titlecase mapping (per-codepoint, like Unicode default
    // titlecase; no word segmentation).
    public String to_title(String text) const {
        if language_value == "tr" or language_value == "az" {
            return __turkic_upper_title(text, true);
        }
        if language_value == "lt" {
            return __lithuanian_upper_title(text, true);
        }
        return text.to_title();
    }
}

private int[] __decode_cps(const ref String text) {
    const isize length = text.length();
    isize count = 0;
    isize offset = 0;
    while offset < length {
        Option<utf8.DecodedCodepoint> decoded = utf8.decode_at(text, offset);
        match decoded {
            Some(value): {
                offset += value.width;
                count += 1;
            }
            None: { throw IndexException(); }
        }
    }
    int[] cps = new int[count];
    offset = 0;
    isize index = 0;
    while offset < length {
        Option<utf8.DecodedCodepoint> decoded = utf8.decode_at(text, offset);
        match decoded {
            Some(value): {
                cps[index] = value.codepoint as int;
                index += 1;
                offset += value.width;
            }
            None: { throw IndexException(); }
        }
    }
    return cps;
}

private String __from_cps(byte[] buffer, isize count) {
    return String.__from_owned(buffer, count);
}

private isize __put(byte[] buffer, isize at, int codepoint) {
    return at + utf8.encode_into(buffer, at, codepoint);
}

// True when U+0049 is followed by U+0307 with no intervening character of
// combining class 0 or 230 (Unicode Before_Dot negation).
private bool __turkic_before_dot(const int[] cps, isize index) {
    const isize count = cps.length();
    isize j = index + 1;
    while j < count {
        const int cp = cps[j];
        if cp == 0x0307 { return true; }
        const int cls = combining_class(cp);
        if cls == 0 or cls == 230 { return false; }
        j += 1;
    }
    return false;
}

// True when U+0307 is preceded by U+0049 with no intervening character of
// combining class 0 or 230 (Unicode After_I).
private bool __turkic_after_i(const int[] cps, isize index) {
    isize j = index - 1;
    while j >= 0 {
        const int cp = cps[j];
        if cp == 0x0049 { return true; }
        const int cls = combining_class(cp);
        if cls == 0 or cls == 230 { return false; }
        j -= 1;
    }
    return false;
}

private String __turkic_lower(const ref String text) {
    const int[] cps = __decode_cps(text);
    const isize count = cps.length();
    byte[] buffer = new byte[count * 4 + 4];
    isize at = 0;
    for i in 0..count {
        const int cp = cps[i];
        if cp == 0x0130 {
            at = __put(buffer, at, 0x0069);
        } else if cp == 0x0049 {
            if __turkic_before_dot(cps, i) {
                at = __put(buffer, at, 0x0069);
            } else {
                at = __put(buffer, at, 0x0131);
            }
        } else if cp == 0x0307 {
            if not __turkic_after_i(cps, i) {
                at = __put(buffer, at, 0x0307);
            }
        } else {
            at = __put(buffer, at, cp);
        }
    }
    const String prepass = __from_cps(buffer, at);
    return prepass.to_lower();
}

private String __turkic_upper_title(const ref String text, bool title) {
    const int[] cps = __decode_cps(text);
    const isize count = cps.length();
    byte[] buffer = new byte[count * 4 + 4];
    isize at = 0;
    for i in 0..count {
        const int cp = cps[i];
        if cp == 0x0069 {
            at = __put(buffer, at, 0x0130);
        } else {
            at = __put(buffer, at, cp);
        }
    }
    const String prepass = __from_cps(buffer, at);
    if title { return prepass.to_title(); }
    return prepass.to_upper();
}

// True when C is followed by a combining-class-230 character with no
// intervening character of combining class 0 (Unicode More_Above).
private bool __lithuanian_more_above(const int[] cps, isize index) {
    const isize count = cps.length();
    isize j = index + 1;
    while j < count {
        const int cls = combining_class(cps[j]);
        if cls == 0 { return false; }
        if cls == 230 { return true; }
        j += 1;
    }
    return false;
}

// True when C is preceded by a Soft_Dotted character with no intervening
// character of combining class 0 or 230 (Unicode After_Soft_Dotted).
private bool __lithuanian_after_soft_dotted(const int[] cps, isize index) {
    isize j = index - 1;
    while j >= 0 {
        const int cp = cps[j];
        if __is_soft_dotted(cp) { return true; }
        const int cls = combining_class(cp);
        if cls == 0 or cls == 230 { return false; }
        j -= 1;
    }
    return false;
}

private String __lithuanian_lower(const ref String text) {
    const int[] cps = __decode_cps(text);
    const isize count = cps.length();
    byte[] buffer = new byte[count * 8 + 8];
    isize at = 0;
    for i in 0..count {
        const int cp = cps[i];
        if cp == 0x00CC {
            at = __put(buffer, at, 0x0069);
            at = __put(buffer, at, 0x0307);
            at = __put(buffer, at, 0x0300);
        } else if cp == 0x00CD {
            at = __put(buffer, at, 0x0069);
            at = __put(buffer, at, 0x0307);
            at = __put(buffer, at, 0x0301);
        } else if cp == 0x0128 {
            at = __put(buffer, at, 0x0069);
            at = __put(buffer, at, 0x0307);
            at = __put(buffer, at, 0x0303);
        } else if cp == 0x0049 and __lithuanian_more_above(cps, i) {
            at = __put(buffer, at, 0x0069);
            at = __put(buffer, at, 0x0307);
        } else if cp == 0x004A and __lithuanian_more_above(cps, i) {
            at = __put(buffer, at, 0x006A);
            at = __put(buffer, at, 0x0307);
        } else if cp == 0x012E and __lithuanian_more_above(cps, i) {
            at = __put(buffer, at, 0x012F);
            at = __put(buffer, at, 0x0307);
        } else {
            at = __put(buffer, at, cp);
        }
    }
    const String prepass = __from_cps(buffer, at);
    return prepass.to_lower();
}

private String __lithuanian_upper_title(const ref String text, bool title) {
    const int[] cps = __decode_cps(text);
    const isize count = cps.length();
    byte[] buffer = new byte[count * 4 + 4];
    isize at = 0;
    for i in 0..count {
        const int cp = cps[i];
        if cp == 0x0307 and __lithuanian_after_soft_dotted(cps, i) {
            continue;
        }
        at = __put(buffer, at, cp);
    }
    const String prepass = __from_cps(buffer, at);
    if title { return prepass.to_title(); }
    return prepass.to_upper();
}
