unit ctor_implicit_throw;

use cstd.stdio;

unsafe int outer_dtors;
unsafe int inner_dtors;

const class Boom : Exception {
    Boom() { }
}

nocopy struct Inner {
    int id;
    Inner() {
        id = 1;
        // SAFETY: the test deliberately throws in the member constructor.
        unsafe { throw new Boom(); }
    }
    ~Inner() {
        // SAFETY: test counter.
        unsafe { inner_dtors += 1; }
    }
    Inner(move Inner o) { id = o.id; }
    void operator=(move Inner o) { id = o.id; }
}

nocopy struct Outer {
    Inner inner;
    int tag;
    ~Outer() {
        // SAFETY: test counter.
        unsafe { outer_dtors += 1; }
    }
    Outer() { }
    Outer(move Outer o) { tag = o.tag; }
    void operator=(move Outer o) { tag = o.tag; }
}

int main() {
    // SAFETY: the test uses stdout and counters.
    unsafe {
        try {
            Outer o = Outer();
        } catch (Boom e) {
            printf(c"brace inner=%d outer=%d\n", inner_dtors, outer_dtors);
        }
        try {
            Outer o = Outer();
        } catch (Boom e) {
            printf(c"decl inner=%d outer=%d\n", inner_dtors, outer_dtors);
        }
    }
    return 0;
}
