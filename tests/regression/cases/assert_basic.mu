unit assert_basic;

use std.debug;
use cstd.stdio;
use std.string;

int main() {
    assert(true);
    assert(1 + 1 == 2, "math");
    try {
        assert(false, "boom");
    } catch (AssertionException error) {
        if error.message.length() == 0 {
            return 1;
        }
        if error.source.line == 0 {
            return 2;
        }
        if error.source.file.length() == 0 {
            return 3;
        }
        if not error.message.contains("boom") {
            return 4;
        }
        // SAFETY: the test writes to stdout only.
        unsafe { printf(c"assert ok\n"); }
    }
    bool interface_catch = false;
    try {
        assert(false);
    } catch (Exception error) {
        interface_catch = true;
    }
    if not interface_catch {
        return 5;
    }
    return 0;
}
