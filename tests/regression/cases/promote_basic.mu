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
    int via_field() { return inner.twice(); }
    int via_this_field() const { return this.inner.get(); }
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
        if w.via_field() != 10 { return 10; }
        if w.via_this_field() != 5 { return 11; }
        WAll wa = {};
        wa.v = 9;
        if wa.get() != 9 { return 3; }
        puts(c"promote basic ok");
    }
    return 0;
}