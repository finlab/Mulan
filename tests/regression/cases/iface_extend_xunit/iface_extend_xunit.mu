unit iface_extend_xunit;

use cstd.stdio;
use liba.defs;
use liba.ext;

int main() {
    S s = {5};
    if s.extra() != 6 { return 1; }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"iface extend xunit ok"); }
    return 0;
}
