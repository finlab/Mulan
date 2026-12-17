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

#if sizeof(lib.types.Box<int>) == 4 {
    const int G = 1;
}
#else {
    const int G = 0;
}

#if sizeof(Box<long>) == 8 {
    const int H = 1;
}
#else {
    const int H = 0;
}

#if sizeof(lib.types.Box<P>) == 16 {
    const int I = 1;
}
#else {
    const int I = 0;
}

struct GBox { Box<int> b; }

#if sizeof(GBox) == 4 {
    const int J = 1;
}
#else {
    const int J = 0;
}

int main() {
    if A != 1 or B != 1 or C != 1 or D != 1 or E != 1 or F != 1 or G != 1 or H != 1
        or I != 1 or J != 1 {
        return 1;
    }
    lib.types.P p = {};
    Wrap w = {};
    lib.types.Box<int> b = {};
    lib.types.Box<lib.types.P> bp = {};
    GBox gb = {};
    if sizeof(p) as int != 16 {
        return 2;
    }
    if sizeof(w) as int != 24 {
        return 3;
    }
    if sizeof(b) as int != 4 {
        return 4;
    }
    if sizeof(bp) as int != 16 {
        return 5;
    }
    if sizeof(gb) as int != 4 {
        return 6;
    }
    // SAFETY: the test writes to stdout only.
    unsafe { printf(c"imported sizeof ok\n"); }
    return 0;
}