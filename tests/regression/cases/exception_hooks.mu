unit exception_hooks;

use cstd.stdio;

unsafe int caught;

const class Boom : Exception {
    Boom() { }
}

// Manual-lifecycle struct whose move assignment throws.
nocopy struct S {
    int v;
    S(int x) { v = x; }
    ~S() { }
    S(move S o) { v = o.v; o.v = -1; }
    void operator=(move S o) {
        // SAFETY: the test deliberately throws from the move assignment.
        if o.v == 666 { unsafe { throw new Boom(); } }
        v = o.v;
        o.v = -1;
    }
}

int assign_via() {
    S x = S(666);
    S y = S(1);
    y = move x;
    return y.v;
}

// Manual-lifecycle struct whose move constructor throws when consumed by value.
nocopy struct Buf {
    int n;
    Buf(int k) { n = k; }
    ~Buf() { }
    Buf(move Buf o) {
        n = o.n;
        // SAFETY: the test deliberately throws from the move constructor.
        if n == 42 { unsafe { throw new Boom(); } }
    }
    void operator=(move Buf o) { n = o.n; }
}

Buf make_buf() {
    Buf b = Buf(42);
    return move b;
}

void take_buf(Buf b) { }

// A class member initialized by `new Obj(0)` where Obj's constructor throws.
class Obj {
    int v;
    Obj(int x) {
        // SAFETY: the test deliberately throws from the member constructor.
        if x == 0 { unsafe { throw new Boom(); } }
        v = x;
    }
}

class Holder {
    Obj o;
    Holder() : o(new Obj(0)) { }
}

int main() {
    // SAFETY: the test uses stdout and its own counter.
    unsafe {
        try {
            int r = assign_via();
        } catch (Boom e) {
            caught += 1;
        }
        try {
            take_buf(make_buf());
        } catch (Boom e) {
            caught += 1;
        }
        try {
            Holder h = new Holder();
        } catch (Boom e) {
            caught += 1;
        }
        printf(c"caught=%d\n", caught);
    }
    return 0;
}
