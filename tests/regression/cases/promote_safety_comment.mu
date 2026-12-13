unit promote_safety_comment;

use cstd.stdio;

struct Inner {
    int v;
    int get() const { return v; }
}

struct W {
    Inner* p;
    // SAFETY: p points to a live Inner for the duration of every promoted access.
    unsafe promote *p;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio and owns its locals.
    unsafe {
        Inner inner = {};
        inner.v = 5;
        W w = { &inner };
        if w.get() != 5 { return 1; }
        puts(c"promote safety comment ok");
    }
    return 0;
}