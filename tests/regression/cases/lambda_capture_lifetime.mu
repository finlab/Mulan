unit lambda_capture_lifetime;

// By-value lambda captures of values with lifecycle payloads copy through their hooks.
use cstd.stdio;
use std.option;
use std.string;

struct Payload {
    String s;
}

String payload() { return "0123456789abcdefghijklmnopqrstuvwxyz".repeat(4); }

int main() {
    String s = payload();
    Option<String> a = Some(payload());
    Payload p = Payload(s = payload());
    auto fs = lambda [s] () => s.length();
    auto fa = lambda [a] () => a.is_some();
    auto fp = lambda [p] () => p.s.length();
    int ok = 0;
    if fs() == 144 and fs() == 144 { ok += 1; }
    if fa() and fa() { ok += 1; }
    if fp() == 144 and fp() == 144 { ok += 1; }
    if s.length() == 144 and a.is_some() and p.s.length() == 144 { ok += 1; }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { printf(c"ok=%d\n", ok); }
    return 0;
}
