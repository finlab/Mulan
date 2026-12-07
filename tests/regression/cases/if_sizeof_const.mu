unit if_sizeof_const;

use cstd.stdio;

// A `const` initialized with `sizeof`/`as` is a compile-time constant and is visible to a
// later `#if` (S18.5.R02, S18.5.R04).
struct P { int x; int y; }

const int W = sizeof(int) as int;
const int L = sizeof(long) as int;
const int S = sizeof(P) as int;

#if S == 8 {
    const int C = 1;
}
#else {
    const int C = 2;
}

#if W == 4 {
    const int A = 1;
}
#else {
    const int A = 2;
}

#if L == 8 {
    const int B = 1;
}
#else {
    const int B = 2;
}

int main() {
    if A != 1 or B != 1 {
        return 1;
    }
    if C != 1 {
        return 2;
    }
    // SAFETY: the test writes to stdout only.
    unsafe { printf(c"sizeof const ok\n"); }
    return 0;
}