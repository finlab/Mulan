unit exception_member_op;

use cstd.stdio;

const class Boom : Exception {
    Boom() { }
}

struct S {
    int v;
    static S operator+(S a, S b) {
        // SAFETY: the test deliberately throws.
        unsafe { throw new Boom(); }
    }
    S operator-() const {
        // SAFETY: the test deliberately throws.
        unsafe { throw new Boom(); }
    }
}

int add_via(S a, S b) {
    S c = a + b;
    return c.v;
}

int neg_via(S a) {
    S c = -a;
    return c.v;
}

int main() {
    S a = {};
    S b = {};
    int r = 0;
    // SAFETY: the test uses stdout and its own counter.
    unsafe {
        try {
            r = add_via(a, b);
        } catch (Boom e) {
            r = r + 1;
        }
        try {
            r = r + neg_via(a);
        } catch (Boom e) {
            r = r + 2;
        }
        printf(c"caught %d\n", r);
    }
    return 0;
}
