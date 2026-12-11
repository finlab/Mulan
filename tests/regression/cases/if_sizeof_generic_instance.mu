unit if_sizeof_generic_instance;

use cstd.stdio;

// `sizeof`/`alignof` of same-unit generic instances in directive conditions must agree with
// the HIR layout of the same instantiation at runtime.
struct Box<T> { T v; }
struct Pair<A, B> { A first; B second; }
struct Node<T> { Node<T>* next; T v; }
class CBox<T> { T v; }
union UnionBox<T> { T value; byte[8] raw; }

#if sizeof(Box<int>) == 4 {
    const int A = 1;
}
#else {
    const int A = 0;
}

#if sizeof(Box<Box<int>>) == 4 {
    const int B = 1;
}
#else {
    const int B = 0;
}

#if sizeof(Pair<int, long>) == 16 {
    const int C = 1;
}
#else {
    const int C = 0;
}

#if sizeof(Node<int>) == 2 * sizeof(void*) {
    const int D = 1;
}
#else {
    const int D = 0;
}

#if sizeof(CBox<int>) == sizeof(void*) {
    const int E = 1;
}
#else {
    const int E = 0;
}

#if sizeof(UnionBox<int>) == 8 {
    const int F = 1;
}
#else {
    const int F = 0;
}

int main() {
    if A != 1 or B != 1 or C != 1 or D != 1 or E != 1 or F != 1 {
        return 1;
    }
    // Differential check against the HIR layout of the same instantiations.
    Box<int> b = {};
    Box<Box<int>> nested = {};
    Pair<int, long> p = {};
    Node<int> n = {};
    UnionBox<int> ub = {};
    if sizeof(b) as int != 4 {
        return 2;
    }
    if sizeof(nested) as int != 4 {
        return 3;
    }
    if sizeof(p) as int != 16 {
        return 4;
    }
    if sizeof(n) as int != 2 * (sizeof(void*) as int) {
        return 5;
    }
    if sizeof(ub) as int != 8 {
        return 6;
    }
    // SAFETY: the test writes to stdout only.
    unsafe { printf(c"generic directive sizeof ok\n"); }
    return 0;
}