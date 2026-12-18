unit unit_class_global;

use cstd.stdio;

class C {
    int v;
    C(int x) { v = x; }
    int get() const { return v; }
}

struct Holder { C handle; }

interface Show { int get() const; }

class D : Show {
    int w;
    D(int x) { w = x; }
    int get() const { return w; }
}

const C HANDLE = new C(7);
unsafe C UNSAFE_HANDLE = new C(9);
const Holder H = Holder(new C(11));
const Show SHOW = new D(5);

int main() {
    if HANDLE.v != 7 { return 1; }
    if HANDLE.get() != 7 { return 2; }
    // SAFETY: reads a unit-level unsafe global.
    unsafe {
        if UNSAFE_HANDLE.v != 9 { return 3; }
        if UNSAFE_HANDLE.get() != 9 { return 4; }
    }
    if H.handle.v != 11 { return 5; }
    if SHOW.get() != 5 { return 6; }
    // SAFETY: the test driver owns stdout.
    unsafe { puts(c"unit class global ok"); }
    return 0;
}
