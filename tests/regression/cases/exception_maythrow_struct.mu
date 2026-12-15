unit exception_maythrow_struct;

use cstd.stdio;

const class E : Exception {
    E() { }
}

struct S {
    byte _;
    int f() {
        // SAFETY: deliberate throw.
        unsafe { throw new E(); }
        return 0;
    }
    int g() { return 7; }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        S s = S();
        int v = s.g();
        try {
            s.f();
        } catch (E e) {
            printf(c"%d\n", v);
        }
    }
    return 0;
}
