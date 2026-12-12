unit promote_xunit;

use libx.box;
use cstd.stdio;

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Inner inner = {};
        inner.v = 7;
        W w = { inner };
        if w.get() != 7 { return 1; }
        w.set(8);
        if w.inner.v != 8 { return 2; }
        Box<Inner> b = { inner };
        if b.get() != 7 { return 3; }
        puts(c"promote xunit ok");
    }
    return 0;
}