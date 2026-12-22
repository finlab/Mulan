unit nested_ctor_throw;

use cstd.stdio;
use cstd.stdlib;
use std.mem;

unsafe int inner_full;
unsafe int inner_partial;

const class Boom : Exception {
    Boom() { }
}

nocopy struct Inner {
    int* p;
    Inner(int n) {
        // C heap storage: the constructor throws before the object exists, so the
        // matching destructor never runs (C interop storage is not runtime-tracked).
        // SAFETY: C heap storage for the deliberate throw test (not runtime-tracked).
        unsafe { p = malloc(8) as int*; }
        // SAFETY: the storage was allocated above.
        unsafe { p[0] = n; }
        // SAFETY: the test deliberately throws.
        unsafe { throw new Boom(); }
    }
    ~Inner() {
        // SAFETY: test counter.
        unsafe { inner_full += 1; }
        // SAFETY: p came from C malloc in the constructor.
        unsafe { free(p as void*); }
    }
    Inner(move Inner o) { p = o.p; }
    void operator=(move Inner o) { p = o.p; }
}

nocopy struct Outer {
    Inner inner;
    int tag;
    Outer() : inner(2), tag(9) { }
    ~Outer() {
        // SAFETY: test counter.
        unsafe { inner_partial += 100; }
    }
    Outer(move Outer o) { tag = o.tag; }
    void operator=(move Outer o) { tag = o.tag; }
}

int main() {
    // SAFETY: the test uses stdout and counters.
    unsafe {
        try {
            Outer o = Outer();
        } catch (Boom e) {
            printf(c"full=%d partial=%d\n", inner_full, inner_partial);
        }
    }
    return 0;
}
