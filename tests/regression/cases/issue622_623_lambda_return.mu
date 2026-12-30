unit issue622_623_lambda_return;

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

L idfn(L v) { return move v; }

void rep(int tag) {
    // SAFETY: stdout only.
    unsafe { printf(c"[%d] live=%d dd=%d next=%d\n", tag, live, double_dtor, next_serial); fflush(null); }
}

int main() {
    // 1. delegate assigned function.
    { delegate (L) => L f = idfn; L r = f(L(1)); rep(0); }
    rep(1);

    // 2. delegate assigned lambda identity.
    { delegate (L) => L f = lambda (L v) => v; L r = f(L(2)); rep(0); }
    rep(2);

    // 3. delegate lambda returning new L.
    { delegate (L) => L f = lambda (L v) => L(v.serial); L r = f(L(3)); rep(0); }
    rep(3);

    // 4. immediate lambda call.
    { L r = (lambda (L v) => v)(L(4)); rep(0); }
    rep(4);

    // 5. generic function called with lambda as delegate.
    { L r = call_it(L(5), lambda (L v) => v); rep(0); }
    rep(5);

    // 6. Option.map with lambda identity (suspect).
    { Option<L> a = Some(L(6)); Option<L> b = (move a).map(lambda (L v) => v); rep(0); }
    rep(6);

    // 7. Option.map lambda returning new L.
    { Option<L> a = Some(L(7)); Option<L> b = (move a).map(lambda (L v) => L(v.serial)); rep(0); }
    rep(7);

    return 0;
}

L call_it(L v, delegate (L) => L f) { return f(move v); }

