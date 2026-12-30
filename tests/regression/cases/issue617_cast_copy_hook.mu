unit issue617_cast_copy_hook;

use cstd.stdio;

unsafe int next_serial = 1;
unsafe int live = 0;
unsafe int dropped = 0;
unsafe int double_dtor = 0;
unsafe int[8192] used = [0];

int take_serial() {
    // SAFETY: counter.
    unsafe { int s = next_serial; next_serial += 1; return s; }
}

struct D {
    int serial;
    D() { serial = 0; }
    D(int v) { serial = take_serial(); // SAFETY: counter.
        unsafe { live += 1; } }
    D(const ref D o) { if o.serial != 0 { serial = take_serial(); // SAFETY: counter.
                unsafe { live += 1; } } else { serial = 0; } }
    D(move D o) { serial = o.serial; o.serial = 0; }
    void operator=(const ref D o) { release(); if o.serial != 0 { serial = take_serial(); // SAFETY: counter.
            unsafe { live += 1; } } else { serial = 0; } }
    void operator=(move D o) { release(); serial = o.serial; o.serial = 0; }
    void release() { if serial != 0 { // SAFETY: counter.
            unsafe { if serial > 0 and serial < 8192 { if used[serial] != 0 { double_dtor += 1; } used[serial] = 1; } live -= 1; dropped += 1; } serial = 0; } }
    ~D() { release(); }
}

int f_cast(const ref D x) { return (x as D).serial; }
int f_cast_val(D x) { return (x as D).serial; }

void rep(int tag) {
    // SAFETY: stdout only.
    unsafe { printf(c"[%d] live=%d dropped=%d dd=%d next=%d\n", tag, live, dropped, double_dtor, next_serial); fflush(null); }
}

int main() {
    rep(0);
    {
        D x = D(1);
        rep(1);
        D y = x as D;
        rep(2);
        // SAFETY: read fields.
        unsafe { printf(c"x=%d y=%d\n", x.serial, y.serial); }
    }
    rep(3);

    {
        D x = D(2);
        if f_cast(x) <= 0 { return 1; }
        rep(4);
    }
    rep(5);

    {
        D x = D(3);
        if f_cast_val(move x) <= 0 { return 2; }
        rep(6);
    }
    rep(7);
    return 0;
}
