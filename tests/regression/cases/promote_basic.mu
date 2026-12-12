unit promote_basic;

use cstd.stdio;

struct Inner {
    int v;
    int get() const { return v; }
    void set(int x) { v = x; }
    int twice() { return v * 2; }
    private int secret() { return 7; }
}

struct W {
    Inner inner;
    promote inner;
}

struct WAll {
    Inner inner;
    promote all inner;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        W w = {};
        w.set(5);
        if w.get() != 5 { return 1; }
        if w.twice() != 10 { return 2; }
        WAll wa = {};
        wa.v = 9;
        if wa.get() != 9 { return 3; }
        puts(c"promote basic ok");
    }
    return 0;
}