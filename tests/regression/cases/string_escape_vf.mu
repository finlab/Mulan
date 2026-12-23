// string_escape_vf.mu — `\v` and `\f` string/char escapes produce 0x0B and 0x0C
unit string_escape_vf;

use cstd.stdio;
use std.string;

int main() {
    String s = "a\vb\fc";
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        printf(c"len=%lld b1=%d b3=%d\n", s.length() as long, s.at(1) as int, s.at(3) as int);
        printf(c"char=%d,%d\n", '\v' as int, '\f' as int);
    }
    return 0;
}
