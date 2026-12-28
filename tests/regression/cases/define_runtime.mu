unit define_runtime;

use std.comptime;
use cstd.stdio;
use std.string;

const long N = get_define_int("FOO");
const String S = get_define_string("NAME");

int main() {
    const bool has_foo = is_defined("FOO");
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        printf(c"%ld\n", N);
        printf(c"%s\n", S.cstr());
        int foo_defined = if has_foo { 1 } else { 0 };
        printf(c"%d\n", foo_defined);
        printf(c"%ld\n", get_define_int("MISSING"));
    }
    return 0;
}