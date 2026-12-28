unit if_expr_pending;

use cstd.stdio;
use std.option;

struct Buf {
    int x;
    int get() const { return x; }
}

unsafe int calls = 0;

Buf make() {
    // SAFETY: test counter.
    unsafe { calls += 1; }
    return Buf(7);
}

Option<int> make_opt() {
    // SAFETY: test counter.
    unsafe { calls += 1; }
    return Some(9);
}

int main() {
    int a = if true { 1 } else { make().get() };
    int b = if false { make_opt().unwrap() } else { 2 };
    // SAFETY: test driver only writes to stdout.
    unsafe { printf(c"%d %d %d\n", a, b, calls); }
    return 0;
}
