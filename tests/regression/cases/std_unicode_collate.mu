unit std_unicode_collate;

use cstd.stdio;
use std.collation;
use std.unicode.collate;

int check_strengths() {
    if collate("a", "A") != -1 { return 1; }
    if collate("A", "a") != 1 { return 2; }
    if collate("a", "a") != 0 { return 3; }
    if collate("a", "A", CollationStrength.Primary) != 0 { return 4; }
    if collate("a", "A", CollationStrength.Secondary) != 0 { return 5; }
    if collate("a", "\u{00E1}", CollationStrength.Primary) != 0 { return 6; }
    if collate("a", "\u{00E1}", CollationStrength.Secondary) != -1 { return 7; }
    if collate("\u{00E1}", "\u{00E0}", CollationStrength.Secondary) != -1 { return 8; }
    if collate("abc", "ABC", CollationStrength.Secondary) != 0 { return 9; }
    if collate("abc", "ABC", CollationStrength.Tertiary) != -1 { return 10; }
    if collate("a", "B") != -1 { return 11; }
    if collate("B", "a") != 1 { return 12; }
    return 0;
}

int check_identical_and_variables() {
    if collate("\u{00E9}", "e\u{0301}", CollationStrength.Identical) != 0 { return 1; }
    if collate("\u{00C5}", "A\u{030A}", CollationStrength.Identical) != 0 { return 2; }
    if collate("\u{0001}a", "a", CollationStrength.Tertiary) != 0 { return 3; }
    if collate("\u{0001}a", "a", CollationStrength.Identical) != -1 { return 4; }
    if collate("a-b", "ab") != 0 { return 5; }
    if collate("a-b", "ab", CollationStrength.Quaternary) != -1 { return 6; }
    if collate("a-b", "ab", CollationStrength.Quaternary,
               CollationAlternate.NonIgnorable) != -1 {
        return 7;
    }
    if collate("a-b", "ab", CollationStrength.Tertiary,
               CollationAlternate.NonIgnorable) != -1 {
        return 8;
    }
    if collate("a b", "ab") != 0 { return 9; }
    if collate("a b", "ab", CollationStrength.Quaternary,
               CollationAlternate.NonIgnorable) != -1 {
        return 10;
    }
    return 0;
}

int check_implicit_weights() {
    if collate("\u{17000}", "\u{4E00}") != -1 { return 1; }
    if collate("\u{4E00}", "\u{4E01}") != -1 { return 2; }
    if collate("\u{4E00}", "\u{3400}") != -1 { return 3; }
    if collate("\u{3400}", "\u{E000}") != -1 { return 4; }
    if collate("\u{9FFF}", "\u{FA0E}") != -1 { return 5; }
    if collate("\u{4E00}", "\u{4E00}") != 0 { return 6; }
    if collate("", "") != 0 { return 7; }
    if collate("", "a") != -1 { return 8; }
    if collate("a", "") != 1 { return 9; }
    return 0;
}

int check_malformed() {
    byte[] malformed = [0xC3 as byte, 0x28 as byte];
    String bad = "";
    // SAFETY: the test only checks that collate rejects malformed bytes.
    unsafe { bad = String.from_bytes_unchecked(malformed); }
    bool rejected = false;
    try { int order = collate(bad, "a"); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 1; }
    rejected = false;
    try { int order = collate("a", bad); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 2; }
    return 0;
}

int main() {
    int code = check_strengths();
    if code != 0 { return code; }
    code = check_identical_and_variables();
    if code != 0 { return code * 100 + 1; }
    code = check_implicit_weights();
    if code != 0 { return code * 100 + 2; }
    code = check_malformed();
    if code != 0 { return code * 100 + 3; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"unicode collate ok"); }
    return 0;
}
