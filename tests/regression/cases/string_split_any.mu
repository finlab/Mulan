unit string_split_any;

use cstd.stdio;
use std.string;

int main() {
    String[] parts = "a,b;c，d；e".split_any(",;，；").to_array();
    if parts.length() != 5 or parts[0] != "a" or parts[1] != "b" or
       parts[2] != "c" or parts[3] != "d" or parts[4] != "e" {
        return 1;
    }

    String[] consecutive = ",,".split_any(",").to_array();
    if consecutive.length() != 3 or consecutive[0] != "" or
       consecutive[1] != "" or consecutive[2] != "" {
        return 2;
    }
    String[] trailing = "a,".split_any(",").to_array();
    if trailing.length() != 2 or trailing[0] != "a" or trailing[1] != "" {
        return 3;
    }
    String[] no_separators = "abc".split_any("").to_array();
    if no_separators.length() != 1 or no_separators[0] != "abc" { return 4; }
    String[] empty_source = "".split_any(",").to_array();
    if empty_source.length() != 1 or empty_source[0] != "" { return 5; }
    int count = 0;
    for piece in "x|y".split_any("|;") {
        if piece.length() != 1 { return 6; }
        count += 1;
    }
    if count != 2 { return 7; }

    String[] fields = "  a   b\tc \n d  ".split_whitespace().to_array();
    if fields.length() != 4 or fields[0] != "a" or fields[1] != "b" or
       fields[2] != "c" or fields[3] != "d" {
        return 10;
    }
    if "".split_whitespace().to_array().length() != 0 { return 11; }
    if " \t\r\n\u{000B}\u{000C} ".split_whitespace().to_array().length() != 0 { return 12; }
    String[] single = "word".split_whitespace().to_array();
    if single.length() != 1 or single[0] != "word" { return 13; }
    // Unicode whitespace (e.g. U+3000) is not ASCII whitespace and stays in the field.
    String wide_space = "a\u{3000}b";
    String[] unicode_ws = wide_space.split_whitespace().to_array();
    if unicode_ws.length() != 1 or unicode_ws[0] != wide_space { return 14; }
    int words = 0;
    for word in "one two\nthree".split_whitespace() {
        if word.length() == 0 { return 15; }
        words += 1;
    }
    if words != 3 { return 16; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"string split any ok"); }
    return 0;
}
