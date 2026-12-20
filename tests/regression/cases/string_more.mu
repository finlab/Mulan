unit string_more;

use cstd.stdio;
use std.string;

int main() {
    String[] none = "".lines();
    if none.length() != 0 { return 1; }
    String[] one = "hello".lines();
    if one.length() != 1 or one[0] != "hello" { return 2; }
    String[] trailing = "a\n".lines();
    if trailing.length() != 1 or trailing[0] != "a" { return 3; }
    String[] lf = "a\nb\n".lines();
    if lf.length() != 2 or lf[0] != "a" or lf[1] != "b" { return 4; }
    String[] crlf = "a\r\nb\r\n".lines();
    if crlf.length() != 2 or crlf[0] != "a" or crlf[1] != "b" { return 5; }
    String[] blanks = "\n\n".lines();
    if blanks.length() != 2 or blanks[0] != "" or blanks[1] != "" { return 6; }
    String[] lone_cr = "a\rb".lines();
    if lone_cr.length() != 1 or lone_cr[0] != "a\rb" { return 7; }

    if "hello world".replace("l", "L") != "heLLo worLd" { return 10; }
    if "hello".replace("xyz", "!") != "hello" { return 11; }
    if "aé中aé中".replace("é中", "!") != "a!a!" { return 12; }
    if "aaa".replace("aa", "b") != "ba" { return 13; }
    if "abcdef".replace("abcd", "x") != "xef" { return 14; }
    bool rejected = false;
    try { String bad = "abc".replace("", "x"); }
    catch (InvalidOperationError e) { rejected = true; }
    if not rejected { return 15; }

    Option<isize> last = last_index_of("banana", "ana");
    match last {
        Some(position): { if position != 3 { return 20; } }
        None: { return 21; }
    }
    if last_index_of("banana", "xyz").is_some() { return 22; }
    match last_index_of("abc", "") {
        Some(position): { if position != 3 { return 23; } }
        None: { return 24; }
    }
    if index_of("banana", "ana").unwrap() != 1 { return 25; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"string more ok"); }
    return 0;
}
