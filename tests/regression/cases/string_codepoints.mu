unit string_codepoints;

use cstd.stdio;
use std.string;

int main() {
    String s = "aé中";
    if s.length() != 6 or s.codepoint_count() != 3 { return 1; }
    if s.codepoint_at(0) != 97 or s.codepoint_at(1) != 233 or
       s.codepoint_at(2) != 20013 {
        return 2;
    }
    if s.is_ascii() or not "abc".is_ascii() or not "".is_ascii() { return 3; }

    isize codepoints = 0;
    int codepoint_sum = 0;
    for cp in s.codepoints() {
        codepoints += 1;
        codepoint_sum += cp;
    }
    if codepoints != 3 or codepoint_sum != 20343 { return 4; }

    isize byte_count = 0;
    int byte_sum = 0;
    for b in s.bytes() {
        byte_count += 1;
        byte_sum += b as int;
    }
    if byte_count != 6 or byte_sum != 1046 { return 5; }

    isize index_count = 0;
    for b in s {
        index_count += 1;
    }
    if index_count != 6 { return 6; }

    if s.substr(0, 1) != "a" or s.substr(1, 2) != "é" or
       s.substr(3, 3) != "中" or s.substr(6, 0) != "" {
        return 7;
    }
    bool rejected = false;
    try { String bad = s.substr(2, 1); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 8; }
    rejected = false;
    try { String bad = s.substr(1, 1); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 9; }
    rejected = false;
    try { String bad = s.substr(1, 7); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 10; }
    rejected = false;
    try { String bad = s.substr(-1, 1); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 11; }

    String padded = "  hi  ";
    if padded.trim() != "hi" or padded.trim_start() != "hi  " or
       padded.trim_end() != "  hi" {
        return 12;
    }
    if "aBc".to_ascii_upper() != "ABC" { return 13; }

    Option<isize> found = s.index_of("中");
    match found {
        Some(position): { if position != 3 { return 14; } }
        None: { return 15; }
    }
    if s.index_of("x").is_some() { return 16; }

    rejected = false;
    try { int missing = s.codepoint_at(3); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 17; }
    rejected = false;
    try { int missing = s.codepoint_at(-1); }
    catch (IndexException e) { rejected = true; }
    if not rejected { return 18; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"string codepoints ok"); }
    return 0;
}
