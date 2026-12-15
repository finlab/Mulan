unit exception_ctor;

use cstd.stdio;

unsafe int live;

const class Boom : Exception {
    Boom() { }
}

class C {
    int x;
    C(int y) {
        // SAFETY: the test driver owns this counter.
        unsafe { live += 1; }
        x = y;
        // SAFETY: the test deliberately throws from a constructor.
        unsafe { throw new Boom(); }
    }
    ~C() {
        // SAFETY: the test driver owns this counter.
        unsafe { live -= 1; }
    }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        try {
            C c = new C(7);
            printf(c"not reached %d\n", c.x);
        } catch (Boom e) {
            printf(c"caught %d\n", live);
        }
    }
    return 0;
}