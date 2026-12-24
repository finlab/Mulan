unit std_unicode_segment;

use cstd.stdio;
use std.cursors;
use std.unicode.segment;

bool same_segments(String[] actual, String[] expected) {
    if actual.length() != expected.length() { return false; }
    for i in 0..actual.length() {
        if actual[i] != expected[i] { return false; }
    }
    return true;
}

int check_graphemes() {
    if not same_segments("".graphemes().to_array(), []) { return 1; }
    if not same_segments("abc".graphemes().to_array(), ["a", "b", "c"]) { return 2; }
    if not same_segments("a\u{000D}\u{000A}b".graphemes().to_array(),
                         ["a", "\u{000D}\u{000A}", "b"]) {
        return 3;
    }
    if not same_segments("e\u{301}".graphemes().to_array(), ["e\u{301}"]) { return 4; }
    if not same_segments("a\u{0007}b".graphemes().to_array(),
                         ["a", "\u{0007}", "b"]) {
        return 5;
    }
    if not same_segments("\u{1100}\u{1161}\u{11A8}".graphemes().to_array(),
                         ["\u{1100}\u{1161}\u{11A8}"]) {
        return 6;
    }
    if not same_segments("\u{0600}a".graphemes().to_array(), ["\u{0600}a"]) { return 7; }
    if not same_segments("\u{0915}\u{093E}".graphemes().to_array(),
                         ["\u{0915}\u{093E}"]) {
        return 8;
    }
    if not same_segments(
           "\u{1F469}\u{200D}\u{1F469}\u{200D}\u{1F467}\u{200D}\u{1F466}".graphemes().to_array(),
           ["\u{1F469}\u{200D}\u{1F469}\u{200D}\u{1F467}\u{200D}\u{1F466}"]) {
        return 9;
    }
    if not same_segments("\u{1F469}\u{1F3FB}\u{200D}\u{1F469}".graphemes().to_array(),
                         ["\u{1F469}\u{1F3FB}\u{200D}\u{1F469}"]) {
        return 10;
    }
    if not same_segments("a\u{200D}\u{2701}".graphemes().to_array(),
                         ["a\u{200D}", "\u{2701}"]) {
        return 11;
    }
    if not same_segments("\u{1F1FA}\u{1F1F8}\u{1F1EB}\u{1F1F7}".graphemes().to_array(),
                         ["\u{1F1FA}\u{1F1F8}", "\u{1F1EB}\u{1F1F7}"]) {
        return 12;
    }
    if not same_segments("\u{1F1E6}\u{1F1E7}\u{1F1E8}".graphemes().to_array(),
                         ["\u{1F1E6}\u{1F1E7}", "\u{1F1E8}"]) {
        return 13;
    }
    return 0;
}

int check_words() {
    if not same_segments("".words().to_array(), []) { return 1; }
    if not same_segments("Hello, world!".words().to_array(),
                         ["Hello", ",", " ", "world", "!"]) {
        return 2;
    }
    if not same_segments("don't stop".words().to_array(), ["don't", " ", "stop"]) {
        return 3;
    }
    if not same_segments("3.14".words().to_array(), ["3.14"]) { return 4; }
    if not same_segments("123,456".words().to_array(), ["123,456"]) { return 5; }
    if not same_segments("a-b".words().to_array(), ["a", "-", "b"]) { return 6; }
    if not same_segments("\u{65E5}\u{672C}\u{8A9E}".words().to_array(),
                         ["\u{65E5}", "\u{672C}", "\u{8A9E}"]) {
        return 7;
    }
    if not same_segments("a  b".words().to_array(), ["a", "  ", "b"]) { return 8; }
    if not same_segments("\u{1F469}\u{200D}\u{1F469}".words().to_array(),
                         ["\u{1F469}\u{200D}\u{1F469}"]) {
        return 9;
    }
    return 0;
}

int check_sentences() {
    if not same_segments("".sentences().to_array(), []) { return 1; }
    if not same_segments("Hi. Bye!".sentences().to_array(), ["Hi. ", "Bye!"]) {
        return 2;
    }
    if not same_segments("A.  B.".sentences().to_array(), ["A.  ", "B."]) { return 3; }
    if not same_segments("Hello world. How are you? Fine!".sentences().to_array(),
                         ["Hello world. ", "How are you? ", "Fine!"]) {
        return 4;
    }
    if not same_segments("just text".sentences().to_array(), ["just text"]) {
        return 5;
    }
    if not same_segments("a\u{2028}b".sentences().to_array(), ["a\u{2028}", "b"]) {
        return 6;
    }
    if not same_segments("No.5".sentences().to_array(), ["No.5"]) { return 7; }
    if not same_segments("U.S.A.".sentences().to_array(), ["U.S.A."]) { return 8; }
    if not same_segments("Hello. world".sentences().to_array(), ["Hello. world"]) {
        return 9;
    }
    return 0;
}

int check_cursor() {
    WordCursor cursor = "".words();
    if cursor.next().is_some() { return 1; }
    if cursor.next().is_some() { return 2; }

    String source = "ab cd";
    WordCursor parts_cursor = source.words();
    source = "zz";
    if not same_segments(parts_cursor.to_array(), ["ab", " ", "cd"]) { return 3; }

    GraphemeCursor gc = "e\u{301}x".graphemes();
    match gc.next() {
        Some(v): { if v != "e\u{301}" { return 4; } }
        None: { return 5; }
    }
    match gc.next() {
        Some(v): { if v != "x" { return 6; } }
        None: { return 7; }
    }
    if gc.next().is_some() { return 8; }
    return 0;
}

int check_malformed_utf8() {
    byte[] malformed = [0xC3 as byte, 0x28 as byte];
    String bad = "";
    // SAFETY: the test only checks that segmentation rejects malformed bytes.
    unsafe { bad = String.from_bytes_unchecked(malformed); }
    bool rejected = false;
    try { GraphemeCursor c = bad.graphemes(); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 1; }
    rejected = false;
    try { WordCursor c = bad.words(); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 2; }
    rejected = false;
    try { SentenceCursor c = bad.sentences(); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 3; }
    return 0;
}

int main() {
    int code = check_graphemes();
    if code != 0 { return code; }
    code = check_words();
    if code != 0 { return code; }
    code = check_sentences();
    if code != 0 { return code; }
    code = check_cursor();
    if code != 0 { return code; }
    code = check_malformed_utf8();
    if code != 0 { return code; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"unicode segment ok"); }
    return 0;
}
