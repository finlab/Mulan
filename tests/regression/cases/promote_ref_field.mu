unit promote_ref_field;

use cstd.stdio;

struct Inner {
    int v;
}

struct W {
    Inner inner;
    promote all inner;
}

struct Holder {
    W w;
    ref W get() { return w; }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Holder h = {};
        h.get().v = 5;
        if h.w.inner.v != 5 { return 1; }
        puts(c"promote ref field ok");
    }
    return 0;
}