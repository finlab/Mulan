public unit;

use cstd.stdio;
use ua;

public nocopy nomove struct B {
    B() {
        // SAFETY: the test driver owns stdout.
        unsafe { putchar('B'); }
    }
    ~B() {
        // SAFETY: the test driver owns stdout.
        unsafe { putchar('b'); }
    }
}

public unsafe B unit_b = B();
