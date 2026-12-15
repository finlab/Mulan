unit exception_dynamic_call;

use cstd.stdio;

const class Err : Exception {
    Err() { }
}

interface I {
    int get();
}

class C : I {
    C() { }
    int get() {
        // SAFETY: the test deliberately throws.
        unsafe { throw new Err(); }
    }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        dynamic I value = new C();
        try {
            int result = value.get();
            printf(c"unexpected %d\n", result);
            return 1;
        } catch (Err error) {
            puts(c"dynamic caught");
            return 0;
        }
    }
}
