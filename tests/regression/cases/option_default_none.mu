unit option_default_none;

use cstd.stdio;
use std.option;

class C { int v; }

struct S {
    Option<C> o;
    Option<int> n;
}

int main() {
    Option<int> a = Option<int>();
    Option<String> b = Option<String>();
    if a.is_some() { return 1; }
    if b.is_some() { return 2; }
    S st = {};
    if st.o.is_some() { return 3; }
    if st.n.is_some() { return 4; }
    Option<C>[] arr = new Option<C>[2];
    if arr[0].is_some() { return 5; }
    if arr[1].is_some() { return 6; }
    // SAFETY: the test driver owns stdout.
    unsafe { puts(c"option default none ok"); }
    return 0;
}
