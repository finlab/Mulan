unit std_unicode_line_break;

use cstd.stdio;
use std.cursors;
use std.unicode.line_break;

bool same_segments(String[] actual, String[] expected) {
    if actual.length() != expected.length() { return false; }
    for i in 0..actual.length() {
        if actual[i] != expected[i] { return false; }
    }
    return true;
}

int check_basic() {
    if not same_segments("".line_breaks().to_array(), []) { return 1; }
    if not same_segments("hello world".line_breaks().to_array(),
                         ["hello ", "world"]) {
        return 2;
    }
    if not same_segments("a-b".line_breaks().to_array(), ["a-", "b"]) { return 3; }
    if not same_segments("a.b".line_breaks().to_array(), ["a.b"]) { return 4; }
    if not same_segments("person(s)".line_breaks().to_array(), ["person(s)"]) {
        return 5;
    }
    if not same_segments("3.14".line_breaks().to_array(), ["3.14"]) { return 6; }
    if not same_segments("100%".line_breaks().to_array(), ["100%"]) { return 7; }
    if not same_segments("a\u{00A0}b".line_breaks().to_array(), ["a\u{00A0}b"]) {
        return 8;
    }
    if not same_segments("e\u{301}x y".line_breaks().to_array(),
                         ["e\u{301}x ", "y"]) {
        return 9;
    }
    return 0;
}

int check_breaks() {
    if not same_segments("a\u{000A}b".line_breaks().to_array(),
                         ["a\u{000A}", "b"]) {
        return 1;
    }
    if not same_segments("a\u{000D}\u{000A}b".line_breaks().to_array(),
                         ["a\u{000D}\u{000A}", "b"]) {
        return 2;
    }
    if not same_segments("a\u{000D}b".line_breaks().to_array(),
                         ["a\u{000D}", "b"]) {
        return 3;
    }
    if not same_segments("a\u{000C}b".line_breaks().to_array(),
                         ["a\u{000C}", "b"]) {
        return 4;
    }
    if not same_segments("a\u{200B} b".line_breaks().to_array(),
                         ["a\u{200B} ", "b"]) {
        return 5;
    }
    if not same_segments("a\u{200D}b".line_breaks().to_array(), ["a\u{200D}b"]) {
        return 6;
    }
    return 0;
}

int check_unicode() {
    if not same_segments("\u{65E5}\u{672C}\u{8A9E}".line_breaks().to_array(),
                         ["\u{65E5}", "\u{672C}", "\u{8A9E}"]) {
        return 1;
    }
    if not same_segments("\u{1F1FA}\u{1F1F8}\u{1F1EB}\u{1F1F7}".line_breaks().to_array(),
                         ["\u{1F1FA}\u{1F1F8}", "\u{1F1EB}\u{1F1F7}"]) {
        return 2;
    }
    if not same_segments(
           "\u{1F469}\u{200D}\u{1F469}\u{200D}\u{1F467}".line_breaks().to_array(),
           ["\u{1F469}\u{200D}\u{1F469}\u{200D}\u{1F467}"]) {
        return 3;
    }
    if not same_segments("a  b".line_breaks().to_array(), ["a  ", "b"]) {
        return 4;
    }
    return 0;
}

int check_cursor() {
    LineBreakCursor empty = "".line_breaks();
    if empty.next().is_some() { return 1; }
    if empty.next().is_some() { return 2; }

    String source = "ab cd";
    LineBreakCursor cursor = source.line_breaks();
    source = "zz";
    if not same_segments(cursor.to_array(), ["ab ", "cd"]) { return 3; }

    LineBreakCursor one = "abc".line_breaks();
    match one.next() {
        Some(v): { if v != "abc" { return 4; } }
        None: { return 5; }
    }
    if one.next().is_some() { return 6; }
    return 0;
}

int check_malformed_utf8() {
    byte[] malformed = [0xC3 as byte, 0x28 as byte];
    String bad = "";
    // SAFETY: the test only checks that line breaking rejects malformed bytes.
    unsafe { bad = String.from_bytes_unchecked(malformed); }
    bool rejected = false;
    try { LineBreakCursor c = bad.line_breaks(); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 1; }
    return 0;
}

int main() {
    int code = check_basic();
    if code != 0 { return code; }
    code = check_breaks();
    if code != 0 { return code; }
    code = check_unicode();
    if code != 0 { return code; }
    code = check_cursor();
    if code != 0 { return code; }
    code = check_malformed_utf8();
    if code != 0 { return code; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"unicode line break ok"); }
    return 0;
}
