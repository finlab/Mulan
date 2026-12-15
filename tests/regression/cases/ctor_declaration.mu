unit ctor_declaration;

use cstd.stdio;

unsafe int ctors;

struct S {
    int x;
    S() {
        x = 7;
        // SAFETY: the test driver owns this counter.
        unsafe { ctors += 1; }
    }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        S a = S();
        printf(c"a.x=%d ctors=%d\n", a.x, ctors);
        S b = S();
        printf(c"b.x=%d ctors=%d\n", b.x, ctors);
    }
    return 0;
}

