unit exception_subscript;

use cstd.stdio;

const class Boom : Exception {
    Boom() { }
}

struct S {
    byte _;
    int operator[](isize i) {
        // SAFETY: the test deliberately throws from a subscript.
        unsafe { throw new Boom(); }
    }
}

class C {
    C() { }
    int operator[](isize i) {
        // SAFETY: the test deliberately throws from a subscript.
        unsafe { throw new Boom(); }
    }
}

int via_struct(S s) { return s[0]; }

int via_class(C c) { return c[0]; }

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        S s = {};
        C c = new C();
        int r = 0;
        try {
            r = via_struct(s);
        } catch (Boom e) {
            r = r + 1;
        }
        try {
            r = r + via_class(c);
        } catch (Boom e) {
            r = r + 2;
        }
        printf(c"caught %d\n", r);
    }
    return 0;
}