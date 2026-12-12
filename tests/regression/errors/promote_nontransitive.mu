unit promote_nontransitive;

use cstd.stdio;

struct Leaf { int v; int f() { return v; } }
struct Mid { Leaf leaf; promote all leaf; }
struct W { Mid mid; promote all mid; }
int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        W w = {};
        int value = w.f();
        if value >= 0 { return 1; }
    }
    return 0;
}