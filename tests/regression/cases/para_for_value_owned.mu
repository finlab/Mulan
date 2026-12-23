// para_for_value_owned — `para for` value results with lifecycle elements construct each
// result slot through its hook instead of sharing payloads with the section local.
unit para_for_value_owned;

use cstd.stdio;
use std.option;
use std.string;

struct Payload {
    String s;
}

int main() {
    int[2] a = [1, 2];
    String[] b = para for x in a { "0123456789abcdefghijklmnopqrstuvwxyz".repeat(4) };
    String[2] sa = [
        "0123456789abcdefghijklmnopqrstuvwxyz".repeat(3),
        "second-0123456789abcdefghijklmnopqrstuvwxyz".repeat(2)
    ];
    String[] c = para for x in sa { x };
    Payload[] p = para for x in a {
        Payload(s = "payload-0123456789abcdefghijklmnopqrstuvwxyz".repeat(2))
    };
    Option<String>[] o = para for x in a {
        Some("option-0123456789abcdefghijklmnopqrstuvwxyz".repeat(2))
    };
    int[] ints = para for x in a { x * 2 };
    int ok = 0;
    if b.length() == 2 { ok += 1; }
    if b[0].length() == 144 { ok += 1; }
    if c.length() == 2 { ok += 1; }
    if c[0].length() == 108 and c[1].length() == 86 { ok += 1; }
    if p.length() == 2 { ok += 1; }
    if p[0].s.length() == 88 and p[1].s.length() == 88 { ok += 1; }
    if o.length() == 2 { ok += 1; }
    if o[0].is_some() and o[1].is_some() { ok += 1; }
    if ints.length() == 2 and ints[0] == 2 and ints[1] == 4 { ok += 1; }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { printf(c"ok=%d\n", ok); }
    return 0;
}
