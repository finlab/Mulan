unit main;

use cstd.stdio;
use ifacedef.defs;

struct Box : ifacedef.defs.Named {
    int pad;

    int id() { return 41; }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Box b = {0};
        if b.tagv() == 41 and b.offset() == 42 { puts(c"xunit default ok"); }
    }
    return 0;
}