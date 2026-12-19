unit literals;

use cstd.stdio;
use std.string;

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        String lit = "abc";
        if lit.length() == 3 {
            puts(c"len literal ok");
        }
        int n = 0;
        String hi = "hi";
        for i in 0..hi.length() {
            n += hi.codepoint_at(i);
        }
        if n == 209 {
            puts(c"iter literal ok");
        }
    }
    return 0;
}