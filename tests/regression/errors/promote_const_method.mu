unit promote_const_method;

use cstd.stdio;

struct Inner { int v; int get() const { return v; } void set(int x) { v = x; } }
struct W { Inner inner; promote inner; }
int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Inner inner = {};
        const W w = { inner };
        w.set(1);
    }
    return 0;
}