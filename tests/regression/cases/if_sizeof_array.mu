unit if_sizeof_array;

use cstd.stdio;

// `sizeof`/`alignof` of array types in directive conditions must agree with the HIR layout of
// the same type at runtime.
struct P { int x; long y; }
const int N = 4;

#if sizeof(P[2]) == 32 {
    const int A = 1;
}
#else {
    const int A = 0;
}

#if sizeof(int[N]) == 16 {
    const int B = 1;
}
#else {
    const int B = 0;
}

#if sizeof(int[2][4]) == 32 {
    const int C = 1;
}
#else {
    const int C = 0;
}

#if sizeof(int*[2]) == 2 * sizeof(void*) {
    const int D = 1;
}
#else {
    const int D = 0;
}

#if sizeof(int[]) == sizeof(void*) {
    const int E = 1;
}
#else {
    const int E = 0;
}

int main() {
    if A != 1 or B != 1 or C != 1 or D != 1 or E != 1 {
        return 1;
    }
    // Differential check against the HIR layout of the same array types.
    P[2] p2 = {};
    int[2][4] grid = {};
    int*[2] ptrs = {};
    if sizeof(p2) as int != 32 {
        return 2;
    }
    if sizeof(grid) as int != 32 {
        return 3;
    }
    if sizeof(ptrs) as int != 2 * (sizeof(void*) as int) {
        return 4;
    }
    // SAFETY: the test writes to stdout only.
    unsafe { printf(c"array sizeof ok\n"); }
    return 0;
}