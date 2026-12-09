unit move_only_field_transfer;

use cstd.stdio;
use std.mem;

// A derived-lifecycle aggregate moves by storage transfer (S07.4.R02.1): the move must
// zero the source so the moved-out resource is freed exactly once, for locals, by-value
// parameters and returns.

unsafe int frees;

nocopy struct Res {
    int* p;
    Res() {
        p = mu_alloc(8) as int*;
        // SAFETY: storage allocated above.
        unsafe { p[0] = 7; }
    }
    Res(move Res o) {
        p = o.p;
        o.p = null;
    }
    void operator=(move Res o) {
        if p != null { mu_free(p as void*); }
        p = o.p;
        o.p = null;
    }
    ~Res() {
        if p != null {
            mu_free(p as void*);
            p = null;
            // SAFETY: the test driver owns this counter.
            unsafe { frees += 1; }
        }
    }
}

struct Holder {
    Res r;
}

Holder keep(Holder h) {
    return move h;
}

void sink(Holder h) {
}

int main() {
    {
        Holder a = {};
        Holder b = move a;
        // SAFETY: the test driver only reads its own copy.
        unsafe {
            if b.r.p == null { puts(c"local move lost payload"); return 1; }
        }
    }
    // SAFETY: reading the test-driver counter.
    unsafe {
        if frees != 1 { printf(c"local frees %d\n", frees); return 2; }
    }
    {
        Holder c = {};
        sink(move c);
    }
    // SAFETY: reading the test-driver counter.
    unsafe {
        if frees != 2 { printf(c"argument frees %d\n", frees); return 3; }
    }
    {
        Holder d = {};
        Holder e = keep(move d);
        // SAFETY: the test driver only reads its own copy.
        unsafe {
            if e.r.p == null { puts(c"return move lost payload"); return 4; }
        }
    }
    // SAFETY: reading the test-driver counter.
    unsafe {
        if frees != 3 { printf(c"return frees %d\n", frees); return 5; }
        printf(c"frees %d\n", frees);
        puts(c"move only field ok");
    }
    return 0;
}
