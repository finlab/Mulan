unit variant_multi_unwind;

use cstd.stdio;

// A variant copy constructor that throws after copying an earlier payload slot must drop
// exactly the slots whose copy completed (07 S07.4.R07, decision A).

unsafe int drops;
unsafe int armed;

const class Boom : Exception {
    Boom() { }
}

struct A {
    int v;
    A(int x) { v = x; }
    A(const ref A o) { v = o.v; }
    A(move A o) { v = o.v; o.v = -1; }
    void operator=(const ref A o) { v = o.v; }
    void operator=(move A o) { v = o.v; o.v = -1; }
    ~A() {
        // SAFETY: the test driver owns the counter.
        unsafe { drops += 1; }
    }
}

struct B {
    int v;
    B(int x) { v = x; }
    B(const ref B o) {
        // SAFETY: the test deliberately throws while armed.
        unsafe { if armed != 0 { throw new Boom(); } }
        v = o.v;
    }
    B(move B o) { v = o.v; o.v = -1; }
    void operator=(const ref B o) { v = o.v; }
    void operator=(move B o) { v = o.v; o.v = -1; }
    ~B() {}
}

variant Pair { Both A, B; None; }

int main() {
    // SAFETY: the test driver owns the counters and throws its own exceptions.
    unsafe {
        Pair source = Both(A(1), B(2));
        int drops_before = drops;
        armed = 1;
        bool caught = false;
        try {
            Pair copy = source;
        } catch (Boom e) {
            caught = true;
        }
        armed = 0;
        if not caught { puts(c"expected throw"); return 1; }
        // Only the already-copied A payload slot is destroyed.
        if drops != drops_before + 1 { puts(c"copied slot cleanup"); return 2; }
        puts(c"variant multi unwind ok");
    }
    return 0;
}
