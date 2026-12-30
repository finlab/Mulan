unit issue619_variant_payload_move;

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

struct HS {
    L l;
    HS(move L v) : l(move v) { }
}

variant V { A HS; B; }

void rep(int tag) {
    // SAFETY: stdout only.
    unsafe { printf(c"[%d] live=%d dd=%d next=%d\n", tag, live, double_dtor, next_serial); fflush(null); }
}

int main() {
    // 1. Valid HS construction through constructor (proper move).
    {
        L x = L(1);
        rep(1);
        HS e = HS(move x);
        rep(2);
        // SAFETY: read field.
        unsafe { printf(c"e.serial=%d\n", e.l.serial); }
    }
    rep(3);

    // 2. Result Err(move HS) payload.
    {
        L x = L(2);
        HS e = HS(move x);
        rep(10);
        Result<Void, HS> r = Err(move e);
        rep(11);
        match r {
            Err(z): { rep(12); }
            Ok(_): { }
        }
        rep(13);
    }
    rep(14);

    // 3. Variant V.A(move HS) payload.
    {
        L x = L(3);
        HS e = HS(move x);
        rep(20);
        V v = V.A(move e);
        rep(21);
        match v { V.A(z): { rep(22); } V.B: { } }
        rep(23);
    }
    rep(24);
    return 0;
}
