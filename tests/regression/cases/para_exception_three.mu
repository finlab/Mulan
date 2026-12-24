unit para_exception_three;

use cstd.stdio;
use std.atomic;

unsafe int created;
unsafe int dropped;

void note_created() {
    // SAFETY: test-driver counter shared across task boundaries; atomic access only.
    unsafe { atomic_fetch_add<int>(&created, 1, MemoryOrder.Relaxed); }
}

void note_dropped() {
    // SAFETY: test-driver counter shared across task boundaries; atomic access only.
    unsafe { atomic_fetch_add<int>(&dropped, 1, MemoryOrder.Relaxed); }
}

int created_count() {
    // SAFETY: test-driver counter; acquire load after join.
    unsafe { return atomic_load<int>(&created, MemoryOrder.Acquire); }
}

int dropped_count() {
    // SAFETY: test-driver counter; acquire load after join.
    unsafe { return atomic_load<int>(&dropped, MemoryOrder.Acquire); }
}

const class Boom : Exception {
    public Boom() { note_created(); }
    ~Boom() { note_dropped(); }
}

int main() {
    int seen = 0;
    try {
        para {
            { throw new Boom(); }
            { throw new Boom(); }
            { throw new Boom(); }
        }
    } catch (Boom e) {
        seen = 1;
    }
    if seen != 1 { return 1; }
    if created_count() != 3 { return 2; }
    if dropped_count() != 3 { return 3; }
    // SAFETY: test driver writes to stdout through C stdio.
    unsafe { puts(c"para exception three ok"); }
    return 0;
}
