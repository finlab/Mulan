// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

// std.collation — shared option enums for std.unicode.collate (DUCET) and
// std.locale.collate (CLDR root + locale tailoring).

public enum CollationStrength {
    Primary,
    Secondary,
    Tertiary,
    Quaternary,
    Identical
}

public enum CollationAlternate {
    NonIgnorable,
    Shifted
}
