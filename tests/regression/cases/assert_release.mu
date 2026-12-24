unit assert_release;

use std.debug;
use cstd.stdio;

int boom() {
    return 1 / 0;
}

int main() {
    // In release this call and every argument are erased; boom must not run.
    debug_assert(boom() == 0, "unreachable");
    try {
        assert(false);
    } catch (AssertionException error) {
        // SAFETY: the test writes to stdout only.
        unsafe { printf(c"release assert ok\n"); }
        return 0;
    }
    return 1;
}