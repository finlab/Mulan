unit const_ref_stdlib;

use cstd.stdio;
use std.string;
use std.string.utf8;
use std.mem;

int main() {
    if not utf8.is_valid("abc") { return 1; }
    if not utf8.is_char_boundary("abc", 2) { return 2; }
    Option<utf8.DecodedCodepoint> d = utf8.decode_at("abc", 1);
    match d {
        Some(x): { if x.codepoint != 98 { return 3; } }
        None: { return 4; }
    }
    if not "a".equals("a") { return 5; }
    if "a".equals("b") { return 6; }
    int[2] dst = [0, 0];
    copy_static(dst, [1, 2]);
    if dst[0] != 1 or dst[1] != 2 { return 7; }
    // SAFETY: the test driver owns stdout.
    unsafe { puts(c"const ref stdlib ok"); }
    return 0;
}
