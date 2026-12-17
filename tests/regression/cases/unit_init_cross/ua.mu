public unit;

use cstd.stdio;

public nocopy nomove struct A {
    A() {
        // SAFETY: the test driver owns stdout.
        unsafe { putchar('A'); }
    }
    ~A() {
        // SAFETY: the test driver owns stdout.
        unsafe { putchar('a'); }
    }
}

public unsafe A unit_a = A();
