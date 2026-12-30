unit issue624_match_guard;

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

variant V { A L; B; }
variant W { X V; Y; }

void rep(int tag) {
    // SAFETY: stdout only.
    unsafe { printf(c"[%d] live=%d dd=%d next=%d\n", tag, live, double_dtor, next_serial); fflush(null); }
}

Option<L> make_opt(int k) { return Some(L(k)); }

int main() {
    // 1. guard if true.
    {
        V v = V.A(L(1));
        int x = match v { V.A(s) if true: { s.serial } else: { 0 } };
        rep(0);
    }
    rep(1);

    // 2. guard if true, scrutinee moved.
    {
        V v = V.A(L(2));
        int x = match move v { V.A(s) if true: { s.serial } else: { 0 } };
        rep(0);
    }
    rep(2);

    // 3. no guard control.
    {
        V v = V.A(L(3));
        int x = match v { V.A(s): { s.serial } V.B: { 0 } };
        rep(0);
    }
    rep(3);
    return 0;
}

