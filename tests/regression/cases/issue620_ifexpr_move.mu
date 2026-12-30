unit issue620_ifexpr_move;

use cstd.stdio;

unsafe int ctor_count = 0;
unsafe int dtor_count = 0;
unsafe int copy_count = 0;
unsafe int move_count = 0;

struct T {
    int id;
    T(int x) { id = x; // SAFETY: counter.
        unsafe { ctor_count += 1; } }
    T(const ref T o) { id = o.id; // SAFETY: counter.
        unsafe { copy_count += 1; ctor_count += 1; } }
    T(move T o) { id = o.id; o.id = -1; // SAFETY: counter.
        unsafe { move_count += 1; ctor_count += 1; } }
    void operator=(const ref T o) { id = o.id; // SAFETY: counter.
        unsafe { copy_count += 1; } }
    void operator=(move T o) { id = o.id; o.id = -1; // SAFETY: counter.
        unsafe { move_count += 1; } }
    ~T() { // SAFETY: counter.
        unsafe { dtor_count += 1; } }
}

void rep(int tag) {
    // SAFETY: stdout only.
    unsafe {
        printf(c"[%d] c=%d d=%d cp=%d mv=%d\n", tag, ctor_count, dtor_count, copy_count, move_count);
        fflush(null);
    }
}

T forward(move T x) { return x; }

int main() {
    // 1. move local in if-expression branch: must move, source becomes moved-from.
    {
        // SAFETY: counters.
        unsafe { ctor_count = 0; dtor_count = 0; copy_count = 0; move_count = 0; }
        T a = T(10);
        T b = T(20);
        T r = if true { move a } else { move b };
        // SAFETY: stdout only.`n        unsafe { printf(c"r.id=%d\n", r.id); }
        rep(1);
    }
    rep(11);

    // 2. move in assignment RHS if-expression branch.
    {
        // SAFETY: counters.
        unsafe { ctor_count = 0; dtor_count = 0; copy_count = 0; move_count = 0; }
        T a = T(10);
        T dst = T(0);
        dst = if true { move a } else { T(30) };
        // SAFETY: stdout only.`n        unsafe { printf(c"dst.id=%d\n", dst.id); }
        rep(2);
    }
    rep(21);

    // 3. move in match expression arm.
    {
        // SAFETY: counters.
        unsafe { ctor_count = 0; dtor_count = 0; copy_count = 0; move_count = 0; }
        int k = 1;
        T a = T(10);
        T r = match k {
            1: { move a }
            else: { T(40) }
        };
        // SAFETY: stdout only.`n        unsafe { printf(c"r.id=%d\n", r.id); }
        rep(3);
    }
    rep(31);

    // 4. move in return statement directly (control).
    {
        // SAFETY: counters.
        unsafe { ctor_count = 0; dtor_count = 0; copy_count = 0; move_count = 0; }
        T a = T(10);
        T r = move a;
        // SAFETY: stdout only.`n        unsafe { printf(c"r.id=%d\n", r.id); }
        rep(4);
    }
    rep(41);

    // 5. move in if-expression, both branches lvalue without move: copy expected.
    {
        // SAFETY: counters.
        unsafe { ctor_count = 0; dtor_count = 0; copy_count = 0; move_count = 0; }
        T a = T(10);
        T b = T(20);
        bool c = true;
        T r = if c { a } else { b };
        rep(5);
    }
    rep(51);
    return 0;
}

