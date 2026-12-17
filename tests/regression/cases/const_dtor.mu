unit const_dtor;

use cstd.stdio;

unsafe int live;

const class Err : Exception {
    Err() { }
}

struct R {
    int v;
    R(int x) {
        v = x;
        // SAFETY: the test driver owns this counter.
        unsafe { live = live + 1; }
    }
    R(const ref R o) {
        v = o.v;
        // SAFETY: the test driver owns this counter.
        unsafe { live = live + 1; }
    }
    R(move R o) { v = o.v; }
    void operator=(const ref R o) { v = o.v; }
    void operator=(move R o) { v = o.v; }
    ~R() {
        // SAFETY: the test driver owns this counter.
        unsafe { live = live - 1; }
    }
}

void scoped() {
    const R r = R(1);
}

void unwind_scope() {
    const R r = R(2);
    // SAFETY: the test deliberately throws while a const local is live.
    unsafe { throw new Err(); }
}

int main() {
    // SAFETY: the test uses stdout and owns the counter.
    unsafe {
        scoped();
        if live != 0 { puts(c"const return dtor not run"); return 1; }
        try {
            unwind_scope();
        } catch (Err e) {
        }
        if live != 0 { puts(c"const unwind dtor not run"); return 2; }
        puts(c"const dtor ok");
    }
    return 0;
}
