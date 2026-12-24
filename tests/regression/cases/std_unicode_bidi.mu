unit std_unicode_bidi;

use cstd.stdio;
use std.unicode.bidi;

bool same_ints(const int[] a, const int[] b) {
    if a.length() != b.length() { return false; }
    for i in 0..a.length() {
        if a[i] != b[i] { return false; }
    }
    return true;
}

bool check_bidi(String text, BidiDirection direction, int expected_para, int[] levels,
                int[] order, String visual) {
    BidiResolution r = text.resolve_bidi(direction);
    if r.paragraph_level != expected_para { return false; }
    if not same_ints(r.levels, levels) { return false; }
    if not same_ints(r.visual_order, order) { return false; }
    if text.to_visual(direction) != visual { return false; }
    return true;
}

int check_classes() {
    if bidi_class(0x41) != BidiClass.LeftToRight { return 1; }
    if bidi_class(0x05D0) != BidiClass.RightToLeft { return 2; }
    if bidi_class(0x0627) != BidiClass.ArabicLetter { return 3; }
    if bidi_class(0x30) != BidiClass.EuropeanNumber { return 4; }
    if bidi_class(0x2B) != BidiClass.EuropeanSeparator { return 5; }
    if bidi_class(0x23) != BidiClass.EuropeanTerminator { return 6; }
    if bidi_class(0x0660) != BidiClass.ArabicNumber { return 7; }
    if bidi_class(0x2C) != BidiClass.CommonSeparator { return 8; }
    if bidi_class(0x0301) != BidiClass.NonspacingMark { return 9; }
    if bidi_class(0x00AD) != BidiClass.BoundaryNeutral { return 10; }
    if bidi_class(0x2029) != BidiClass.ParagraphSeparator { return 11; }
    if bidi_class(0x09) != BidiClass.SegmentSeparator { return 12; }
    if bidi_class(0x20) != BidiClass.WhiteSpace { return 13; }
    if bidi_class(0x21) != BidiClass.OtherNeutral { return 14; }
    if bidi_class(0x202A) != BidiClass.LeftToRightEmbedding { return 15; }
    if bidi_class(0x202D) != BidiClass.LeftToRightOverride { return 16; }
    if bidi_class(0x202B) != BidiClass.RightToLeftEmbedding { return 17; }
    if bidi_class(0x202E) != BidiClass.RightToLeftOverride { return 18; }
    if bidi_class(0x202C) != BidiClass.PopDirectionalFormat { return 19; }
    if bidi_class(0x2066) != BidiClass.LeftToRightIsolate { return 20; }
    if bidi_class(0x2067) != BidiClass.RightToLeftIsolate { return 21; }
    if bidi_class(0x2068) != BidiClass.FirstStrongIsolate { return 22; }
    if bidi_class(0x2069) != BidiClass.PopDirectionalIsolate { return 23; }

    if to_mirrored(0x28) != 0x29 or to_mirrored(0x29) != 0x28 or
       to_mirrored(0x5B) != 0x5D or to_mirrored(0x5D) != 0x5B or
       to_mirrored(0x3C) != 0x3E or to_mirrored(0x61) != 0x61 {
        return 24;
    }

    bool rejected = false;
    try { BidiClass bad = bidi_class(-1); }
    catch (InvalidOperationException e) { rejected = true; }
    if not rejected { return 25; }
    rejected = false;
    try { BidiClass bad = bidi_class(0x110000); }
    catch (InvalidOperationException e) { rejected = true; }
    if not rejected { return 26; }
    rejected = false;
    try { int bad = to_mirrored(-1); }
    catch (InvalidOperationException e) { rejected = true; }
    if not rejected { return 27; }
    rejected = false;
    try { int bad = to_mirrored(0x110000); }
    catch (InvalidOperationException e) { rejected = true; }
    if not rejected { return 28; }
    return 0;
}

int check_basic() {
    if not check_bidi("abc", BidiDirection.Auto, 0, [0, 0, 0], [0, 1, 2], "abc") {
        return 1;
    }
    if not check_bidi("abc", BidiDirection.Ltr, 0, [0, 0, 0], [0, 1, 2], "abc") {
        return 2;
    }
    if not check_bidi("abc", BidiDirection.Rtl, 1, [2, 2, 2], [0, 1, 2], "abc") {
        return 3;
    }
    if not check_bidi("\u{05D0}\u{05D1}", BidiDirection.Auto, 1, [1, 1], [1, 0],
                      "\u{05D1}\u{05D0}") {
        return 4;
    }
    if not check_bidi("\u{05D0}\u{05D1}", BidiDirection.Rtl, 1, [1, 1], [1, 0],
                      "\u{05D1}\u{05D0}") {
        return 5;
    }
    if not check_bidi("a 123", BidiDirection.Ltr, 0, [0, 0, 0, 0, 0], [0, 1, 2, 3, 4],
                      "a 123") {
        return 6;
    }
    if not check_bidi("a 123", BidiDirection.Rtl, 1, [2, 2, 2, 2, 2], [0, 1, 2, 3, 4],
                      "a 123") {
        return 7;
    }
    if not check_bidi("a b\u{2028}c", BidiDirection.Ltr, 0,
                      [0, 0, 0, 0, 0], [0, 1, 2, 3, 4], "a b\u{2028}c") {
        return 8;
    }
    if not check_bidi("(a)", BidiDirection.Auto, 0, [0, 0, 0], [0, 1, 2], "(a)") {
        return 9;
    }
    return 0;
}

int check_mixed() {
    if not check_bidi("abc \u{05D0}\u{05D1} 123", BidiDirection.Auto, 0,
                      [0, 0, 0, 0, 1, 1, 1, 2, 2, 2],
                      [0, 1, 2, 3, 7, 8, 9, 6, 5, 4],
                      "abc 123 \u{05D1}\u{05D0}") {
        return 1;
    }
    if not check_bidi("\u{05D0}\u{05D1}\u{05D2} ", BidiDirection.Rtl, 1,
                      [1, 1, 1, 1], [3, 2, 1, 0], " \u{05D2}\u{05D1}\u{05D0}") {
        return 2;
    }
    // UAX #9 section 3.3.5 bracket pair example (LTR and RTL paragraphs).
    String brackets = "\u{05D0}\u{05D1}(\u{05D2}\u{05D3}[\u{0026}ef].)gh";
    if not check_bidi(brackets, BidiDirection.Ltr, 0,
                      [1, 1, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0],
                      [1, 0, 2, 4, 3, 5, 6, 7, 8, 9, 10, 11, 12, 13],
                      "\u{05D1}\u{05D0}(\u{05D3}\u{05D2}[&ef].)gh") {
        return 3;
    }
    if not check_bidi(brackets, BidiDirection.Rtl, 1,
                      [1, 1, 1, 1, 1, 1, 1, 2, 2, 1, 1, 1, 2, 2],
                      [12, 13, 11, 10, 9, 7, 8, 6, 5, 4, 3, 2, 1, 0],
                      "gh).]ef&[\u{05D3}\u{05D2}(\u{05D1}\u{05D0}") {
        return 4;
    }
    return 0;
}

int check_explicit_and_isolates() {
    if not check_bidi("a\u{202B}b\u{202C}c", BidiDirection.Ltr, 0,
                      [0, -1, 2, -1, 0], [0, 2, 4], "abc") {
        return 1;
    }
    if not check_bidi("a\u{2067}b\u{2069}c", BidiDirection.Auto, 0,
                      [0, 0, 2, 0, 0], [0, 1, 2, 3, 4],
                      "a\u{2067}b\u{2069}c") {
        return 2;
    }
    if not check_bidi("a\u{2068}\u{05D0}\u{2069}b", BidiDirection.Ltr, 0,
                      [0, 0, 1, 0, 0], [0, 1, 2, 3, 4],
                      "a\u{2068}\u{05D0}\u{2069}b") {
        return 3;
    }
    return 0;
}

int check_empty_and_malformed() {
    int[] empty = [];
    if not check_bidi("", BidiDirection.Auto, 0, empty, empty, "") { return 1; }
    if not check_bidi("", BidiDirection.Ltr, 0, empty, empty, "") { return 2; }
    if not check_bidi("", BidiDirection.Rtl, 1, empty, empty, "") { return 3; }

    byte[] malformed = [0xC3 as byte, 0x28 as byte];
    String bad = "";
    // SAFETY: the test only checks that bidi rejects malformed bytes.
    unsafe { bad = String.from_bytes_unchecked(malformed); }
    bool rejected = false;
    try { BidiResolution r = bad.resolve_bidi(BidiDirection.Auto); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 4; }
    rejected = false;
    try { String v = bad.to_visual(BidiDirection.Auto); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 5; }
    return 0;
}

int main() {
    int code = check_classes();
    if code != 0 { return code; }
    code = check_basic();
    if code != 0 { return code * 100; }
    code = check_mixed();
    if code != 0 { return code * 100 + 1; }
    code = check_explicit_and_isolates();
    if code != 0 { return code * 100 + 2; }
    code = check_empty_and_malformed();
    if code != 0 { return code * 100 + 3; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"unicode bidi ok"); }
    return 0;
}
