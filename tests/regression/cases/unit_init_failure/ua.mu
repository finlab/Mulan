public unit;

use cstd.stdio;

public nocopy nomove struct A {
    A() {
        // SAFETY: the test driver owns stdout.
        unsafe { puts(c"init a"); }
    }
    ~A() {
        // SAFETY: the test driver owns stdout.
        unsafe { puts(c"cleanup a"); }
    }
}

public unsafe A unit_a = A();
