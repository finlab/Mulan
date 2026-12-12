unit promote_move_method;

use cstd.stdio;

struct Inner { int v; int take() move { return v; } }
struct W { Inner inner; promote inner; }
int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        W w = {};
        int value = w.take();
        if value >= 0 { return 1; }
    }
    return 0;
}