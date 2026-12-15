unit exception_maythrow_struct_ctor;

use cstd.stdio;

const class E : Exception {
    E() { }
}

struct S {
    int x;
    S(int v) {
        x = v;
        // SAFETY: deliberate throw.
        unsafe { throw new E(); }
    }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        try {
            S s = S(1);
            printf(c"not reached %d\n", s.x);
        } catch (E e) {
            puts(c"caught");
        }
    }
    return 0;
}
