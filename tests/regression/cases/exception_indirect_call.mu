unit exception_indirect_call;

use cstd.stdio;

const class Err : Exception {
    Err() { }
}

type Get = delegate () => int;

int boom() {
    // SAFETY: the test deliberately throws.
    unsafe { throw new Err(); }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Get get = boom;
        try {
            int value = get();
            printf(c"unexpected %d\n", value);
            return 1;
        } catch (Err error) {
            puts(c"indirect caught");
            return 0;
        }
    }
}
