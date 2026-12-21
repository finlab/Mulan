unit variant_prvalue_push;

use cstd.stdio;
use std.string;
use std.vector;

String payload() { return "0123456789abcdefghijklmnopqrstuvwxyz".repeat(4); }

// A prvalue variant argument into Vector<Option<String>> must transfer its managed
// payload into the element slot exactly once (no early release, no double free).
int main() {
    Vector<Option<String>> v = Vector<Option<String>>();
    v.push_back(Some(payload()));
    Option<String> o = v[0];
    String s = o.unwrap();
    // SAFETY: probe driver prints through C stdio.
    unsafe { printf(c"len=%lld head=[%.8s]\n", s.length() as long, s.cstr()); }
    v.clear();
    return 0;
}
