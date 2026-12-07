unit if_generic_body;

use cstd.stdio;

// A generic template body `#if` is expanded at its own source position, so it sees constants
// declared before the template (including a `sizeof` constant) and keeps field order.
struct P { int x; int y; }

const int W = sizeof(P) as int;

struct Box<T> {
    T v;
#if W == 8 {
    int extra;
}
#else {
    int other;
}
}

int main() {
    Box<int> b = {};
    b.v = 1;
    b.extra = 2;
    if sizeof(Box<int>) as int != 8 {
        return 1;
    }
    // SAFETY: the test writes to stdout only.
    unsafe { printf(c"generic body ok\n"); }
    return 0;
}