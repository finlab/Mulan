unit skip_value_cursor;

use cstd.stdio;
use std.string;
use std.cursors;
use std.algorithm;

int main() {
    String s = "a,b,c,d";
    String[] skipped = s.split(",").skip(2).to_array();
    if skipped.length() != 2 { return 1; }
    if skipped[0] != "c" or skipped[1] != "d" { return 2; }
    isize n = s.split(",").skip(10).count();
    if n != 0 { return 3; }
    // SAFETY: test driver writes only through C stdio.
    unsafe { puts(c"skip value cursor ok"); }
    return 0;
}
