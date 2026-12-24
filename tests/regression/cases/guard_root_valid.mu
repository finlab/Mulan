unit guard_root_valid;

use cstd.stdio;
use std.sync;

// S16.1.R07: a guard may be returned from a helper whose root is a ref parameter or
// `this`; the caller then binds the guard to its own root. Moving a guard between locals
// keeps the same root, and releasing all guards restores root mutability.
struct Holder {
    Mutex<int> m;
    Holder() { m = Mutex<int>(5); }
    MutexGuard<int> lock_it() const { return m.lock(); }
}

MutexGuard<int> lock_param(ref Mutex<int> m) {
    return m.lock();
}

int main() {
    {
        Mutex<int> m = Mutex<int>(5);
        {
            MutexGuard<int> g = lock_param(m);
            if g.value() != 5 { return 1; }
            g.value() = 6;
        }
        if m.with(lambda (ref int x) => x) != 6 { return 2; }
    }
    {
        Holder h = Holder();
        {
            MutexGuard<int> g = h.lock_it();
            g.value() = 8;
        }
        if h.m.with(lambda (ref int x) => x) != 8 { return 3; }
    }
    {
        Mutex<int> m = Mutex<int>(7);
        {
            MutexGuard<int> g = m.lock();
            MutexGuard<int> h = move g;
            h.value() = 9;
        }
        if m.with(lambda (ref int x) => x) != 9 { return 4; }
    }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"guard root valid ok"); }
    return 0;
}
