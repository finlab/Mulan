unit promote_private_field;

use cstd.stdio;

struct Inner {
    int v;
    int get() const { return v; }
}

struct W {
    private Inner inner;
    promote all inner;
    W(int x) { inner.v = x; }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        W w = W(5);
        if w.get() != 5 { return 1; }
        w.v = 6;
        if w.get() != 6 { return 2; }
        puts(c"promote private field ok");
    }
    return 0;
}