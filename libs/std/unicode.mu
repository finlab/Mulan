// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.string.utf8;

// std.unicode — table-driven Unicode core properties.
// The binary table is generated from Unicode 15.0.0 by
// tools/unicodegen/gen_unicode.py; do not edit properties.bin by hand.

const auto __PROPERTIES = embed("unicode/properties.bin");

public const int UNICODE_VERSION_MAJOR = 15;
public const int UNICODE_VERSION_MINOR = 0;
public const int UNICODE_VERSION_PATCH = 0;

public struct UnicodeVersion {
    public int major;
    public int minor;
    public int patch;
}

public UnicodeVersion unicode_version() {
    return UnicodeVersion(major = UNICODE_VERSION_MAJOR,
                          minor = UNICODE_VERSION_MINOR,
                          patch = UNICODE_VERSION_PATCH);
}

// Values match CATEGORIES in tools/unicodegen/gen_unicode.py.
public enum GeneralCategory {
    UppercaseLetter,
    LowercaseLetter,
    TitlecaseLetter,
    ModifierLetter,
    OtherLetter,
    NonspacingMark,
    SpacingMark,
    EnclosingMark,
    DecimalNumber,
    LetterNumber,
    OtherNumber,
    ConnectorPunctuation,
    DashPunctuation,
    OpenPunctuation,
    ClosePunctuation,
    InitialPunctuation,
    FinalPunctuation,
    OtherPunctuation,
    MathSymbol,
    CurrencySymbol,
    ModifierSymbol,
    OtherSymbol,
    SpaceSeparator,
    LineSeparator,
    ParagraphSeparator,
    Control,
    Format,
    Surrogate,
    PrivateUse,
    Unassigned
}

private int __checked(utf8.Codepoint codepoint) {
    const int value = codepoint as int;
    if value < 0 or value > 0x10FFFF { throw InvalidOperationError(); }
    return value;
}

private int __read_u32(isize offset) {
    const int b0 = __PROPERTIES[offset] as int;
    const int b1 = __PROPERTIES[offset + 1] as int;
    const int b2 = __PROPERTIES[offset + 2] as int;
    const int b3 = __PROPERTIES[offset + 3] as int;
    return b0 | (b1 << 8) | (b2 << 16) | (b3 << 24);
}

private isize __category_count() {
    return __read_u32(0) as isize;
}

private int __category_at(int codepoint) {
    const isize count = __category_count();
    isize lo = 0;
    isize hi = count;
    while lo + 1 < hi {
        const isize mid = (lo + hi) / 2;
        if (__read_u32(4 + mid * 5) <= codepoint) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    return __PROPERTIES[4 + lo * 5 + 4] as int;
}

private isize __combining_offset() {
    return 4 + __category_count() * 5;
}

private isize __combining_count() {
    return __read_u32(__combining_offset()) as isize;
}

public GeneralCategory category(utf8.Codepoint codepoint) {
    const int id = __category_at(__checked(codepoint));
    return id as GeneralCategory;
}

public bool is_letter(utf8.Codepoint codepoint) {
    const int id = __category_at(__checked(codepoint));
    return id >= 0 and id <= 4;
}

public bool is_uppercase(utf8.Codepoint codepoint) {
    return __category_at(__checked(codepoint)) == 0;
}

public bool is_lowercase(utf8.Codepoint codepoint) {
    return __category_at(__checked(codepoint)) == 1;
}

public bool is_titlecase(utf8.Codepoint codepoint) {
    return __category_at(__checked(codepoint)) == 2;
}

public bool is_mark(utf8.Codepoint codepoint) {
    const int id = __category_at(__checked(codepoint));
    return id >= 5 and id <= 7;
}

public bool is_number(utf8.Codepoint codepoint) {
    const int id = __category_at(__checked(codepoint));
    return id >= 8 and id <= 10;
}

// Decimal digit (General_Category=Nd).
public bool is_digit(utf8.Codepoint codepoint) {
    return __category_at(__checked(codepoint)) == 8;
}

public bool is_alphanumeric(utf8.Codepoint codepoint) {
    const int id = __category_at(__checked(codepoint));
    return (id >= 0 and id <= 4) or (id >= 8 and id <= 10);
}

public bool is_punctuation(utf8.Codepoint codepoint) {
    const int id = __category_at(__checked(codepoint));
    return id >= 11 and id <= 17;
}

public bool is_symbol(utf8.Codepoint codepoint) {
    const int id = __category_at(__checked(codepoint));
    return id >= 18 and id <= 21;
}

public bool is_separator(utf8.Codepoint codepoint) {
    const int id = __category_at(__checked(codepoint));
    return id >= 22 and id <= 24;
}

public bool is_control(utf8.Codepoint codepoint) {
    return __category_at(__checked(codepoint)) == 25;
}

public bool is_format(utf8.Codepoint codepoint) {
    return __category_at(__checked(codepoint)) == 26;
}

public bool is_ascii(utf8.Codepoint codepoint) {
    const int value = codepoint as int;
    return value >= 0 and value <= 0x7F;
}

// Unicode White_Space property (fixed set; independent of the property table).
public bool is_whitespace(utf8.Codepoint codepoint) {
    const int value = __checked(codepoint);
    return (value >= 0x09 and value <= 0x0D) or value == 0x20 or value == 0x85 or
           value == 0xA0 or value == 0x1680 or
           (value >= 0x2000 and value <= 0x200A) or value == 0x2028 or
           value == 0x2029 or value == 0x202F or value == 0x205F or value == 0x3000;
}

// Canonical combining class (0 for starter/base code points).
public int combining_class(utf8.Codepoint codepoint) {
    const int value = __checked(codepoint);
    const isize base = __combining_offset() + 4;
    const isize count = __combining_count();
    if count == 0 { return 0; }
    if value < __read_u32(base) { return 0; }
    isize lo = 0;
    isize hi = count;
    while lo + 1 < hi {
        const isize mid = (lo + hi) / 2;
        if (__read_u32(base + mid * 9) <= value) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    const isize record = base + lo * 9;
    const int start = __read_u32(record);
    const int end = __read_u32(record + 4);
    if value >= start and value <= end {
        return __PROPERTIES[record + 8] as int;
    }
    return 0;
}
