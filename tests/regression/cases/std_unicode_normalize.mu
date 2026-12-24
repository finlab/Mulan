unit std_unicode_normalize;

use cstd.stdio;
use std.string;
use std.unicode.normalize;

bool check_all(String input, String nfc, String nfd, String nfkc, String nfkd) {
    if input.normalize(NormalizationForm.Nfc) != nfc { return false; }
    if input.normalize(NormalizationForm.Nfd) != nfd { return false; }
    if input.normalize(NormalizationForm.Nfkc) != nfkc { return false; }
    if input.normalize(NormalizationForm.Nfkd) != nfkd { return false; }
    return true;
}

bool check_quick(String input, NormalizationQuickCheck nfc, NormalizationQuickCheck nfd,
                 NormalizationQuickCheck nfkc, NormalizationQuickCheck nfkd) {
    if input.quick_check(NormalizationForm.Nfc) != nfc { return false; }
    if input.quick_check(NormalizationForm.Nfd) != nfd { return false; }
    if input.quick_check(NormalizationForm.Nfkc) != nfkc { return false; }
    if input.quick_check(NormalizationForm.Nfkd) != nfkd { return false; }
    return true;
}

bool check_norm_flags(String input, bool nfc, bool nfd, bool nfkc, bool nfkd) {
    if input.is_normalized(NormalizationForm.Nfc) != nfc { return false; }
    if input.is_normalized(NormalizationForm.Nfd) != nfd { return false; }
    if input.is_normalized(NormalizationForm.Nfkc) != nfkc { return false; }
    if input.is_normalized(NormalizationForm.Nfkd) != nfkd { return false; }
    return true;
}

int check_basic() {
    if not check_all("", "", "", "", "") { return 1; }
    if not check_quick("", NormalizationQuickCheck.Yes, NormalizationQuickCheck.Yes,
                       NormalizationQuickCheck.Yes, NormalizationQuickCheck.Yes) {
        return 2;
    }
    if not check_norm_flags("", true, true, true, true) { return 3; }

    if not check_all("\u{E9}", "\u{E9}", "e\u{301}", "\u{E9}", "e\u{301}") { return 4; }
    if not check_quick("\u{E9}", NormalizationQuickCheck.Yes, NormalizationQuickCheck.No,
                       NormalizationQuickCheck.Yes, NormalizationQuickCheck.No) {
        return 5;
    }
    if not check_norm_flags("\u{E9}", true, false, true, false) { return 6; }

    if not check_all("e\u{301}", "\u{E9}", "e\u{301}", "\u{E9}", "e\u{301}") { return 7; }
    if not check_quick("e\u{301}", NormalizationQuickCheck.Maybe,
                       NormalizationQuickCheck.Yes, NormalizationQuickCheck.Maybe,
                       NormalizationQuickCheck.Yes) {
        return 8;
    }
    if not check_norm_flags("e\u{301}", false, true, false, true) { return 9; }

    if not check_all("A\u{301}", "\u{C1}", "A\u{301}", "\u{C1}", "A\u{301}") { return 10; }
    if not check_all("\u{344}", "\u{308}\u{301}", "\u{308}\u{301}",
                     "\u{308}\u{301}", "\u{308}\u{301}") {
        return 11;
    }
    if not check_quick("\u{344}", NormalizationQuickCheck.No, NormalizationQuickCheck.No,
                       NormalizationQuickCheck.No, NormalizationQuickCheck.No) {
        return 12;
    }
    if not check_all("\u{308}\u{301}", "\u{308}\u{301}", "\u{308}\u{301}",
                     "\u{308}\u{301}", "\u{308}\u{301}") {
        return 13;
    }
    if not check_quick("\u{308}\u{301}", NormalizationQuickCheck.Maybe,
                       NormalizationQuickCheck.Yes, NormalizationQuickCheck.Maybe,
                       NormalizationQuickCheck.Yes) {
        return 14;
    }
    if not check_norm_flags("\u{308}\u{301}", true, true, true, true) { return 15; }

    if not check_all("\u{212B}", "\u{C5}", "A\u{30A}", "\u{C5}", "A\u{30A}") { return 16; }
    if not check_norm_flags("\u{212B}", false, false, false, false) { return 17; }
    if not check_all("\u{C5}", "\u{C5}", "A\u{30A}", "\u{C5}", "A\u{30A}") { return 18; }
    if not check_norm_flags("\u{C5}", true, false, true, false) { return 19; }

    if not check_all("\u{1EB7}", "\u{1EB7}", "a\u{323}\u{306}",
                     "\u{1EB7}", "a\u{323}\u{306}") {
        return 20;
    }
    if not check_all("\u{1EB7}\u{301}", "\u{1EB7}\u{301}", "a\u{323}\u{306}\u{301}",
                     "\u{1EB7}\u{301}", "a\u{323}\u{306}\u{301}") {
        return 21;
    }
    if not check_quick("\u{1EB7}\u{301}", NormalizationQuickCheck.Maybe,
                       NormalizationQuickCheck.No, NormalizationQuickCheck.Maybe,
                       NormalizationQuickCheck.No) {
        return 22;
    }
    if not check_norm_flags("\u{1EB7}\u{301}", true, false, true, false) { return 23; }

    if not check_all("\u{1F80}", "\u{1F80}", "\u{3B1}\u{313}\u{345}",
                     "\u{1F80}", "\u{3B1}\u{313}\u{345}") {
        return 24;
    }
    if not check_all("\u{130}", "\u{130}", "I\u{307}", "\u{130}", "I\u{307}") {
        return 25;
    }
    return 0;
}

int check_compatibility() {
    if not check_all("\u{FB01}", "\u{FB01}", "\u{FB01}", "fi", "fi") { return 1; }
    if not check_quick("\u{FB01}", NormalizationQuickCheck.Yes, NormalizationQuickCheck.Yes,
                       NormalizationQuickCheck.No, NormalizationQuickCheck.No) {
        return 2;
    }
    if not check_norm_flags("\u{FB01}", true, true, false, false) { return 3; }
    if not check_all("\u{2460}", "\u{2460}", "\u{2460}", "1", "1") { return 4; }
    if not check_all("\u{BC}", "\u{BC}", "\u{BC}", "1\u{2044}4", "1\u{2044}4") { return 5; }
    if not check_all("\u{337F}", "\u{337F}", "\u{337F}",
                     "\u{682A}\u{5F0F}\u{4F1A}\u{793E}",
                     "\u{682A}\u{5F0F}\u{4F1A}\u{793E}") {
        return 6;
    }
    if not check_all("\u{FF76}\u{FF9E}", "\u{FF76}\u{FF9E}", "\u{FF76}\u{FF9E}",
                     "\u{30AC}", "\u{30AB}\u{3099}") {
        return 7;
    }
    if not check_all("\u{FB03}", "\u{FB03}", "\u{FB03}", "ffi", "ffi") { return 8; }
    if not check_all("\u{FDFA}", "\u{FDFA}", "\u{FDFA}",
                     "\u{635}\u{644}\u{649} \u{627}\u{644}\u{644}\u{647} \u{639}\u{644}\u{64A}\u{647} \u{648}\u{633}\u{644}\u{645}",
                     "\u{635}\u{644}\u{649} \u{627}\u{644}\u{644}\u{647} \u{639}\u{644}\u{64A}\u{647} \u{648}\u{633}\u{644}\u{645}") {
        return 9;
    }
    if not check_quick("\u{FDFA}", NormalizationQuickCheck.Yes, NormalizationQuickCheck.Yes,
                       NormalizationQuickCheck.No, NormalizationQuickCheck.No) {
        return 10;
    }
    return 0;
}

int check_hangul() {
    if not check_all("\u{AC00}", "\u{AC00}", "\u{1100}\u{1161}",
                     "\u{AC00}", "\u{1100}\u{1161}") {
        return 1;
    }
    if not check_quick("\u{AC00}", NormalizationQuickCheck.Yes, NormalizationQuickCheck.No,
                       NormalizationQuickCheck.Yes, NormalizationQuickCheck.No) {
        return 2;
    }
    if not check_norm_flags("\u{AC00}", true, false, true, false) { return 3; }
    if not check_all("\u{1100}\u{1161}", "\u{AC00}", "\u{1100}\u{1161}",
                     "\u{AC00}", "\u{1100}\u{1161}") {
        return 4;
    }
    if not check_quick("\u{1100}\u{1161}", NormalizationQuickCheck.Maybe,
                       NormalizationQuickCheck.Yes, NormalizationQuickCheck.Maybe,
                       NormalizationQuickCheck.Yes) {
        return 5;
    }
    if not check_norm_flags("\u{1100}\u{1161}", false, true, false, true) { return 6; }
    if not check_all("\u{1100}\u{1161}\u{11A8}", "\u{AC01}", "\u{1100}\u{1161}\u{11A8}",
                     "\u{AC01}", "\u{1100}\u{1161}\u{11A8}") {
        return 7;
    }
    if not check_all("\u{AC01}", "\u{AC01}", "\u{1100}\u{1161}\u{11A8}",
                     "\u{AC01}", "\u{1100}\u{1161}\u{11A8}") {
        return 8;
    }
    return 0;
}

int check_ordering_and_composition() {
    if not check_all("A\u{323}\u{301}", "\u{1EA0}\u{301}", "A\u{323}\u{301}",
                     "\u{1EA0}\u{301}", "A\u{323}\u{301}") {
        return 1;
    }
    if not check_all("q\u{307}\u{323}", "q\u{323}\u{307}", "q\u{323}\u{307}",
                     "q\u{323}\u{307}", "q\u{323}\u{307}") {
        return 2;
    }
    if not check_quick("q\u{307}\u{323}", NormalizationQuickCheck.No,
                       NormalizationQuickCheck.No, NormalizationQuickCheck.No,
                       NormalizationQuickCheck.No) {
        return 3;
    }
    if not check_all("a\u{301}\u{327}", "\u{E1}\u{327}", "a\u{327}\u{301}",
                     "\u{E1}\u{327}", "a\u{327}\u{301}") {
        return 4;
    }
    if not check_all("A\u{301}\u{323}", "\u{1EA0}\u{301}", "A\u{323}\u{301}",
                     "\u{1EA0}\u{301}", "A\u{323}\u{301}") {
        return 5;
    }
    if not check_all("A\u{308}\u{301}", "\u{C4}\u{301}", "A\u{308}\u{301}",
                     "\u{C4}\u{301}", "A\u{308}\u{301}") {
        return 6;
    }
    if not check_all("A\u{301}\u{308}", "\u{C1}\u{308}", "A\u{301}\u{308}",
                     "\u{C1}\u{308}", "A\u{301}\u{308}") {
        return 7;
    }
    if not check_all("o\u{31B}\u{301}", "\u{1EDB}", "o\u{31B}\u{301}",
                     "\u{1EDB}", "o\u{31B}\u{301}") {
        return 8;
    }
    if not check_all("o\u{301}\u{31B}", "\u{1EDB}", "o\u{31B}\u{301}",
                     "\u{1EDB}", "o\u{31B}\u{301}") {
        return 9;
    }
    if not check_quick("o\u{301}\u{31B}", NormalizationQuickCheck.No,
                       NormalizationQuickCheck.No, NormalizationQuickCheck.No,
                       NormalizationQuickCheck.No) {
        return 10;
    }
    // Canonical order violation is No even when per-character QC is Yes.
    if "A\u{301}\u{323}".quick_check(NormalizationForm.Nfd) != NormalizationQuickCheck.No {
        return 11;
    }
    if not check_norm_flags("A\u{301}\u{323}", false, false, false, false) { return 12; }
    return 0;
}

int check_malformed_utf8() {
    byte[] malformed = [0xC3 as byte, 0x28 as byte];
    String bad = "";
    // SAFETY: the test only checks that normalization rejects malformed bytes.
    unsafe { bad = String.from_bytes_unchecked(malformed); }
    bool rejected = false;
    try { String s = bad.normalize(NormalizationForm.Nfc); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 1; }
    rejected = false;
    try { NormalizationQuickCheck q = bad.quick_check(NormalizationForm.Nfc); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 2; }
    rejected = false;
    try { bool n = bad.is_normalized(NormalizationForm.Nfc); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 3; }
    // A quick-check No before malformed bytes still scans the whole receiver and throws.
    byte[] no_prefix = "\u{212B}".to_bytes();
    byte[] ordering = "A\u{301}\u{323}".to_bytes();
    byte[] no_tail = new byte[no_prefix.length() + 1];
    for i in 0..no_prefix.length() { no_tail[i] = no_prefix[i]; }
    no_tail[no_prefix.length()] = 0xFF as byte;
    byte[] order_tail = new byte[ordering.length() + 1];
    for i in 0..ordering.length() { order_tail[i] = ordering[i]; }
    order_tail[ordering.length()] = 0xFF as byte;
    String bad_no = "";
    String bad_order = "";
    // SAFETY: the test appends malformed bytes to exercise error scanning.
    unsafe {
        bad_no = String.from_bytes_unchecked(no_tail);
        bad_order = String.from_bytes_unchecked(order_tail);
    }
    rejected = false;
    try { NormalizationQuickCheck q = bad_no.quick_check(NormalizationForm.Nfc); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 4; }
    rejected = false;
    try { bool n = bad_no.is_normalized(NormalizationForm.Nfd); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 5; }
    rejected = false;
    try { NormalizationQuickCheck q = bad_order.quick_check(NormalizationForm.Nfd); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 6; }
    rejected = false;
    try { bool n = bad_order.is_normalized(NormalizationForm.Nfc); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 7; }
    return 0;
}

int main() {
    int code = check_basic();
    if code != 0 { return code; }
    code = check_compatibility();
    if code != 0 { return code; }
    code = check_hangul();
    if code != 0 { return code; }
    code = check_ordering_and_composition();
    if code != 0 { return code; }
    code = check_malformed_utf8();
    if code != 0 { return code; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"unicode normalize ok"); }
    return 0;
}
