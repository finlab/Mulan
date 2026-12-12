unit promote_static_method;

use cstd.stdio;

struct Inner { int v; static int f() { return 1; } }
struct W { Inner inner; promote inner; }
int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        W w = {};
        int value = w.f();
        if value >= 0 { return 1; }
    }
    return 0;
}