unit issue646_static_array_move;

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

struct S {
    L l;
    S(move L v) : l(move v) { }
}

variant V { A L; B; }

void rep(int tag) {
    // SAFETY: stdout only.
    unsafe { printf(c"[%d] live=%d dd=%d next=%d\n", tag, live, double_dtor, next_serial); fflush(null); }
}

int main() {
    // 1. static array literal with move.
    {
        L x = L(1);
        rep(1);
        L[1] arr = [move x];
        rep(2);
        // SAFETY: read field.
        unsafe { printf(c"arr0=%d\n", arr[0].serial); }
    }
    rep(3);

    // 2. dynamic array literal with move.
    {
        L x = L(2);
        rep(10);
        L[] arr = [move x];
        rep(11);
        // SAFETY: read field.
        unsafe { printf(c"arr0=%d\n", arr[0].serial); }
    }
    rep(12);

    // 3. constructor member init with move.
    {
        L x = L(3);
        rep(20);
        S s = S(move x);
        rep(21);
        // SAFETY: read field.
        unsafe { printf(c"s=%d\n", s.l.serial); }
    }
    rep(22);

    // 4. variant construction with move.
    {
        L x = L(4);
        rep(30);
        V v = V.A(move x);
        rep(31);
        match v { V.A(z): { rep(32); } V.B: { rep(32); } }
        rep(33);
    }
    rep(34);

    // 5. Option Some(move x).
    {
        L x = L(5);
        rep(40);
        Option<L> o = Some(move x);
        rep(41);
        match o { Some(z): { rep(42); } None: { } }
        rep(43);
    }
    rep(44);

    // 6. Result Ok(move x).
    {
        L x = L(6);
        rep(50);
        Result<L, int> r = Ok(move x);
        rep(51);
        match r { Ok(z): { rep(52); } Err(_): { } }
        rep(53);
    }
    rep(54);
    return 0;
}
