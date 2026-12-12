unit promote_class_wrapper;

use cstd.stdio;

struct Inner {
    int v;
    int get() const { return v; }
}

class C {
    Inner inner;
    promote all inner;
    C(int x) { inner.v = x; }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        C c = new C(5);
        if c.get() != 5 { return 1; }
        c.v = 6;
        if c.get() != 6 { return 2; }
        puts(c"promote class wrapper ok");
    }
    return 0;
}