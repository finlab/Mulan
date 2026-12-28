unit copy_positions;

use cstd.stdio;
use std.mem;

unsafe int copies;

struct Buf {
    int* p;
    Buf(int n) {
        p = mu_alloc(8) as int*;
        // SAFETY: storage allocated above.
        unsafe { p[0] = n; }
    }
    ~Buf() {
        if p != null {
            mu_free(p as void*);
            p = null;
        }
    }
    Buf(const ref Buf o) {
        // SAFETY: test counter and payload copy.
        unsafe { copies += 1; }
        p = mu_alloc(8) as int*;
        // SAFETY: storage allocated above.
        unsafe { p[0] = o.p[0]; }
    }
    Buf(move Buf o) {
        p = o.p;
        o.p = null;
    }
    void operator=(const ref Buf o) {
        if p != null { mu_free(p as void*); }
        p = mu_alloc(8) as int*;
        // SAFETY: storage allocated above.
        unsafe { p[0] = o.p[0]; }
    }
    void operator=(move Buf o) {
        if p != null { mu_free(p as void*); }
        p = o.p;
        o.p = null;
    }
}

int by_value(Buf b) {
    // SAFETY: the payload was allocated above.
    unsafe { return b.p[0]; }
}

Buf by_return() {
    Buf local = Buf(5);
    return local;
}

int main() {
    // SAFETY: the test uses stdout and reads its own allocations.
    unsafe {
        Buf a = Buf(1);
        Buf b = a;
        printf(c"init %d %d\n", copies, b.p[0]);

        Buf c = by_return();
        printf(c"return %d %d\n", copies, c.p[0]);

        int r = by_value(a);
        printf(c"pass %d %d\n", copies, r);

        bool cond = true;
        Buf d = if cond { a } else { b };
        printf(c"ternary %d %d\n", copies, d.p[0]);

        if c.p == a.p { puts(c"returned value aliases"); return 1; }
        if d.p == a.p { puts(c"ternary aliases"); return 2; }
    }
    return 0;
}
