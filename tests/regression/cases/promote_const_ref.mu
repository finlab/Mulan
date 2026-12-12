unit promote_const_ref;

use cstd.stdio;

struct Inner {
    int v;
    int get() const { return v; }
    ref int at() { return v; }
    void set(int x) { v = x; }
}

struct W {
    Inner inner;
    promote inner;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        W w = {};
        w.at() = 5;
        if w.inner.v != 5 { return 1; }
        w.at() += 2;
        if w.inner.v != 7 { return 2; }

        Inner inner = {};
        inner.v = 9;
        const W cw = { inner };
        if cw.get() != 9 { return 3; }
        puts(c"promote const ref ok");
    }
    return 0;
}