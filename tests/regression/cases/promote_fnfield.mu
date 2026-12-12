unit promote_fnfield;

use cstd.stdio;

int inc(int x) { return x + 1; }

struct Inner {
    (int) => int f;
    int v;
}

struct W {
    Inner inner;
    promote all inner;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        W w = {};
        w.inner.f = inc;
        if w.f(4) != 5 { return 1; }
        puts(c"promote fnfield ok");
    }
    return 0;
}