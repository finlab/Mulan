unit promote_overload;

use cstd.stdio;

struct Inner {
    int v;
    int f() { return 1; }
    int f(int x) { return x + v; }
}

struct W {
    Inner inner;
    promote inner;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        W w = {};
        w.inner.v = 2;
        if w.f() != 1 { return 1; }
        if w.f(3) != 5 { return 2; }
        puts(c"promote overload ok");
    }
    return 0;
}
