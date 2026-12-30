unit issue618_aggregate_move_literal;

use cstd.stdio;

unsafe int next_serial = 1;
unsafe int live = 0;
unsafe int double_dtor = 0;
unsafe int[8192] used = [0];

int take_serial() {
    // SAFETY: counter.
    unsafe { int s = next_serial; next_serial += 1; return s; }
}

struct L {
    int serial;
    L() { serial = 0; }
    L(int v) { serial = take_serial(); // SAFETY: counter.
        unsafe { live += 1; } }
    L(const ref L o) { if o.serial != 0 { serial = take_serial(); // SAFETY: counter.
                unsafe { live += 1; } } else { serial = 0; } }
    L(move L o) { serial = o.serial; o.serial = 0; }
    void operator=(const ref L o) { release(); if o.serial != 0 { serial = take_serial(); // SAFETY: counter.
            unsafe { live += 1; } } else { serial = 0; } }
    void operator=(move L o) { release(); serial = o.serial; o.serial = 0; }
    void release() { if serial != 0 { // SAFETY: counter.
            unsafe { if serial > 0 and serial < 8192 { if used[serial] != 0 { double_dtor += 1; } used[serial] = 1; } live -= 1; } serial = 0; } }
    ~L() { release(); }
}

nocopy struct M {
    int serial;
    M() { serial = 0; }
    M(int v) { serial = take_serial(); // SAFETY: counter.
        unsafe { live += 1; } }
    M(move M o) { serial = o.serial; o.serial = 0; }
    void operator=(move M o) { release(); serial = o.serial; o.serial = 0; }
    void release() { if serial != 0 { // SAFETY: counter.
            unsafe { if serial > 0 and serial < 8192 { if used[serial] != 0 { double_dtor += 1; } used[serial] = 1; } live -= 1; } serial = 0; } }
    ~M() { release(); }
}

struct HS { L l; }
struct HM { M m; }

void rep(int tag) {
    // SAFETY: stdout only.
    unsafe { printf(c"[%d] live=%d dd=%d next=%d\n", tag, live, double_dtor, next_serial); fflush(null); }
}

int main() {
    // 1. copyable L moved into aggregate literal.
    {
        L x = L(1);
        rep(1);
        HS e = { move x };
        rep(2);
        // SAFETY: read fields.
        unsafe { printf(c"e.serial=%d\n", e.l.serial); }
    }
    rep(3);

    // 2. move-only M moved into aggregate literal.
    {
        M m = M(2);
        rep(10);
        HM h = { move m };
        rep(11);
        // SAFETY: read fields.
        unsafe { printf(c"h.serial=%d\n", h.m.serial); }
    }
    rep(12);
    return 0;
}
