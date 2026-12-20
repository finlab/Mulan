unit string_methods;

use cstd.stdio;
use std.string;

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        String t = "hello world";
        if t.length() != 11 { return 2; }
        Option<isize> found = t.index_of("world");
        match found {
            Some(position): { if position != 6 { return 3; } }
            None: { return 3; }
        }
        if t.index_of("xyz").is_some() { return 4; }
        if not t.starts_with("hello") { return 5; }
        if not t.ends_with("world") { return 6; }
        if t.starts_with("world") { return 7; }
        if t.length() == 0 { return 8; }

        String e = String();
        if e.length() != 0 { return 10; }

        String c = "abc";
        if c != "abc" { return 11; }
        char* p = c.cstr();
        if p[3] != 0 { return 12; }
        if c[1] != (98 as byte) { return 13; }

        puts(c"string methods ok");
    }
    return 0;
}