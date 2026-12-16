unit struct_iface_default_xunit;

use cstd.stdio;
use ifacedef.defs;

struct Box : Named {
    int pad;

    int id() { return 41; }
}

int main() {
    // SAFETY: the test uses stdout.
    unsafe {
        Box b = {0};
        if b.tagv() == 41 and b.offset() == 42 { puts(c"xunit default ok"); }
    }
    return 0;
}
