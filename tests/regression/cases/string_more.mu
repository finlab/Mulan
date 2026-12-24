unit string_more;

use cstd.stdio;
use std.string;

int main() {
    String[] none = "".lines().to_array();
    if none.length() != 0 { return 1; }
    String[] one = "hello".lines().to_array();
    if one.length() != 1 or one[0] != "hello" { return 2; }
    String[] trailing = "a\n".lines().to_array();
    if trailing.length() != 1 or trailing[0] != "a" { return 3; }
    String[] lf = "a\nb\n".lines().to_array();
    if lf.length() != 2 or lf[0] != "a" or lf[1] != "b" { return 4; }
    String[] crlf = "a\r\nb\r\n".lines().to_array();
    if crlf.length() != 2 or crlf[0] != "a" or crlf[1] != "b" { return 5; }
    String[] blanks = "\n\n".lines().to_array();
    if blanks.length() != 2 or blanks[0] != "" or blanks[1] != "" { return 6; }
    String[] lone_cr = "a\rb".lines().to_array();
    if lone_cr.length() != 1 or lone_cr[0] != "a\rb" { return 7; }

    String[] split_parts = "a,b,".split(",").to_array();
    if split_parts.length() != 3 or split_parts[0] != "a" or
       split_parts[1] != "b" or split_parts[2] != "" {
        return 8;
    }
    String[] split_empty = "".split(",").to_array();
    if split_empty.length() != 1 or split_empty[0] != "" { return 9; }
    String[] split_whole = "abc".split("").to_array();
    if split_whole.length() != 1 or split_whole[0] != "abc" { return 50; }
    int part_count = 0;
    for part in "x;y".split(";") {
        if part.length() != 1 { return 51; }
        part_count += 1;
    }
    if part_count != 2 { return 52; }
    if ",".join("a,b,c".split(",")) != "a,b,c" { return 53; }
    if "-".join("".split(",")) != "" { return 54; }
    if "|".join("solo".split(",")) != "solo" { return 55; }

    if "hello world".replace("l", "L") != "heLLo worLd" { return 10; }
    if "hello".replace("xyz", "!") != "hello" { return 11; }
    if "aé中aé中".replace("é中", "!") != "a!a!" { return 12; }
    if "aaa".replace("aa", "b") != "ba" { return 13; }
    if "abcdef".replace("abcd", "x") != "xef" { return 14; }
    bool rejected = false;
    try { String bad = "abc".replace("", "x"); }
    catch (InvalidOperationException e) { rejected = true; }
    if not rejected { return 15; }

    Option<isize> last = "banana".last_index_of("ana");
    match last {
        Some(position): { if position != 3 { return 20; } }
        None: { return 21; }
    }
    if "banana".last_index_of("xyz").is_some() { return 22; }
    match "abc".last_index_of("") {
        Some(position): { if position != 3 { return 23; } }
        None: { return 24; }
    }
    if "banana".index_of("ana").unwrap() != 1 { return 25; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"string more ok"); }
    return 0;
}
