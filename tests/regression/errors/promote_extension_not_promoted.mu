unit promote_extension_not_promoted;

use cstd.stdio;

struct Inner { int v; }
extend Inner { int ext() { return v; } }
struct W { Inner inner; promote inner; }
int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        W w = {};
        int value = w.ext();
        if value >= 0 { return 1; }
    }
    return 0;
}