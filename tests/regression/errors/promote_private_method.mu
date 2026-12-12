unit promote_private_method;

use cstd.stdio;

struct Inner { int v; private int secret() { return v; } }
struct W { Inner inner; promote inner; }
int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        W w = {};
        int value = w.secret();
        if value >= 0 { return 1; }
    }
    return 0;
}