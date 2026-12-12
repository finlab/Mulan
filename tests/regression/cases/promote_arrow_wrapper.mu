unit promote_arrow_wrapper;

use cstd.stdio;

struct Inner {
    int v;
    int get() const { return v; }
}

struct W {
    Inner inner;
    promote all inner;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        W w = {};
        W* p = &w;
        p->v = 5;
        if p->get() != 5 { return 1; }
        puts(c"promote arrow wrapper ok");
    }
    return 0;
}