unit string_slices;

use cstd.stdio;
use std.string;

int main() {
    if "hello".left(2) != "he" or "hello".left(0) != "" or
       "hello".left(10) != "hello" {
        return 1;
    }
    if "hello".right(2) != "lo" or "hello".right(0) != "" or
       "hello".right(10) != "hello" {
        return 2;
    }
    String s = "aé中";
    if s.left(1) != "a" or s.left(3) != "aé" or s.right(3) != "中" {
        return 3;
    }
    bool rejected = false;
    try { String bad = s.left(2); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 4; }
    rejected = false;
    try { String bad = s.right(2); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 5; }
    rejected = false;
    try { String bad = s.left(-1); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 6; }

    if s.codepoint_left(2) != "aé" or s.codepoint_left(3) != "aé中" or
       s.codepoint_left(0) != "" or s.codepoint_left(10) != s {
        return 10;
    }
    if s.codepoint_right(2) != "é中" or s.codepoint_right(1) != "中" or
       s.codepoint_right(0) != "" or s.codepoint_right(10) != s {
        return 11;
    }
    rejected = false;
    try { String bad = s.codepoint_left(-1); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 12; }
    rejected = false;
    try { String bad = s.codepoint_right(-1); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 13; }

    if "abc".left_pad(5) != "  abc" or "abc".left_pad(5, '0') != "00abc" or
       "abc".left_pad(2) != "abc" {
        return 20;
    }
    if "abc".right_pad(5) != "abc  " or "abc".right_pad(5, '0') != "abc00" or
       "abc".right_pad(2) != "abc" {
        return 21;
    }
    if "é".left_pad(3) != " é" or "é".right_pad(3) != "é " {
        return 22;
    }
    rejected = false;
    try { String bad = "a".left_pad(-1); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 23; }
    rejected = false;
    try { String bad = "a".left_pad(3, '\xFF'); }
    catch (InvalidOperationException e) { rejected = true; }
    if not rejected { return 24; }

    if "é".codepoint_left_pad(3) != "  é" or "é".codepoint_right_pad(3) != "é  " {
        return 30;
    }
    if "a".codepoint_left_pad(3, 0x4E2D) != "中中a" or
       "a".codepoint_right_pad(3, 0x4E2D) != "a中中" {
        return 31;
    }
    if "aé中".codepoint_left_pad(3) != "aé中" or
       "aé中".codepoint_right_pad(2) != "aé中" {
        return 32;
    }
    rejected = false;
    try { String bad = "a".codepoint_left_pad(2, 0xD800); }
    catch (InvalidOperationException e) { rejected = true; }
    if not rejected { return 33; }
    rejected = false;
    try { String bad = "a".codepoint_right_pad(-1); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 34; }
    rejected = false;
    try { String bad = "a".codepoint_left_pad(1, 0xD800); }
    catch (InvalidOperationException e) { rejected = true; }
    if not rejected { return 35; }
    rejected = false;
    try { String bad = "a".codepoint_right_pad(1, 0xD800); }
    catch (InvalidOperationException e) { rejected = true; }
    if not rejected { return 36; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"string slices ok"); }
    return 0;
}
