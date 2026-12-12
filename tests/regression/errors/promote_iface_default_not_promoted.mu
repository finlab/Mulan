unit promote_iface_default_not_promoted;

use cstd.stdio;

interface I { int m() { return 1; } }
struct Inner : I { int v; }
struct W { Inner inner; promote inner; }
int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        W w = {};
        int value = w.m();
        if value >= 0 { return 1; }
    }
    return 0;
}