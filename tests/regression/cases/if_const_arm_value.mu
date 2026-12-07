unit if_const_arm_value;

use cstd.stdio;

// The value a `#if` reads belongs to the declaration selected in the arm (not a same-named
// constant of a dead arm), and a `sizeof` constant is visible to a function-body `#if`.
struct P { int x; int y; }

const int W = sizeof(P) as int;

#if W == 8 {
    const int B = 2;
}
#else {
    const int B = 3;
}

int main() {
#if W == 8 {
    const int C = 1;
}
#else {
    const int C = 0;
}
#if B == 2 {
    const int D = 1;
}
#else {
    const int D = 0;
}
#if sizeof(P) == 8 {
    const int E = 1;
}
#else {
    const int E = 0;
}
    if D != 1 {
        return 1;
    }
    if C != 1 {
        return 2;
    }
    if E != 1 {
        return 3;
    }
    // SAFETY: the test writes to stdout only.
    unsafe { printf(c"const arm value ok\n"); }
    return 0;
}