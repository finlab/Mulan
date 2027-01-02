unit issue728_locale_float;
use cstd.stdio;
use cstd.locale;
use std.parse;
use std.string;
int main() {
    // SAFETY: set process locale for this probe.
    unsafe { setlocale(4, c"fa-IR"); }
    String out = f"{12.5:.1f}";
    // SAFETY: print.
    unsafe { printf(c"out=%s\n", out.cstr()); }
    match parse_float("2.25") {
        Ok(v): {
            if v != 2.25 { return 1; }
            // SAFETY: print.
            unsafe { puts(c"issue728 ok"); }
        }
        Err(e): { return 2; }
    }
    return 0;
}
