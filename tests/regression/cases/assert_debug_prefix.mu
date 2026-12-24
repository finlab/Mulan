unit assert_debug_prefix;

use std.debug;
use cstd.stdio;
use std.string;

int main() {
    try {
        debug_assert(false);
    } catch (AssertionException error) {
        if not error.message.starts_with("debug assertion failed") {
            return 1;
        }
        // SAFETY: the test writes to stdout only.
        unsafe { printf(c"debug assert ok\n"); }
        return 0;
    }
    return 2;
}
