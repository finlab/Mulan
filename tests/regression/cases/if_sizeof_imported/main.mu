unit main;

use cstd.stdio;
use lib.types;

// Imported public types are visible to directive sizeof, both unqualified through a direct
// `use` and unit-qualified; non-public types are not exported.
#if sizeof(P) == 16 {
    const int A = 1;
}
#else {
    const int A = 0;
}

#if sizeof(lib.types.P) == 16 {
    const int B = 1;
}
#else {
    const int B = 0;
}

#if sizeof(E) == 4 {
    const int C = 1;
}
#else {
    const int C = 0;
}

struct Wrap { P p; int z; }

#if sizeof(Wrap) == 24 {
    const int D = 1;
}
#else {
    const int D = 0;
}

#if sizeof(String) == 3 * sizeof(void*) {
    const int E = 1;
}
#else {
    const int E = 0;
}

#if sizeof(lib.types.C) == sizeof(void*) {
    const int F = 1;
}
#else {
    const int F = 0;
}

int main() {
    if A != 1 or B != 1 or C != 1 or D != 1 or E != 1 or F != 1 {
        return 1;
    }
    lib.types.P p = {};
    Wrap w = {};
    if sizeof(p) as int != 16 {
        return 2;
    }
    if sizeof(w) as int != 24 {
        return 3;
    }
    // SAFETY: the test writes to stdout only.
    unsafe { printf(c"imported sizeof ok\n"); }
    return 0;
}