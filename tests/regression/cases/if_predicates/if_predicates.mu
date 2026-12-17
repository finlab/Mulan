unit if_predicates;

use iflib.lib;
use cstd.stdio;

struct Plain { int x; }
struct PodWrap { Plain p; Plain q; }
union U { int a; short b; }
const struct K { const int x = 1; }
nocopy nomove struct NoCopy { int x; ~NoCopy() {} }
nocopy nomove struct NoAssign { int x; }
struct Wrap<T> { T v; }

#if is_pod(Plain) and copyable(Plain) and movable(Plain) and has_default(Plain) and is_value(Plain) {
    const int A = 1;
}
#else {
    #error "Plain traits"
}

#if is_pod(PodWrap) and is_pod(U) and union_member_safe(U) and packed_safe(U) {
    const int B = 2;
}
#else {
    #error "aggregate traits"
}

#if is_const(K) and not is_const(Plain) and is_value(K) {
    const int C = 3;
}
#else {
    #error "const trait"
}

#if not copyable(NoCopy) and not movable(NoCopy) {
    const int D = 4;
}
#else {
    #error "NoCopy traits"
}

#if is_pod(int) and is_pod(int*) and is_pod(int[3]) and not is_pod(int[]) {
    const int E = 5;
}
#else {
    #error "scalar traits"
}

#if is_reference(int[]) and not is_reference(int) and is_class(iflib.lib.Cls) and not is_class(Plain) {
    const int F = 6;
}
#else {
    #error "reference traits"
}

#if is_pod(iflib.lib.P) and is_const(iflib.lib.K) and copyable(iflib.lib.P) {
    const int G = 7;
}
#else {
    #error "imported traits"
}

#if is_pod(Wrap<int>) and not is_pod(Wrap<String>) and copyable(Wrap<String>) {
    const int H = 8;
}
#else {
    #error "generic traits"
}

#if not is_pod(String) and copyable(String) and movable(String) and has_default(String) {
    const int I = 9;
}
#else {
    #error "String traits"
}

#if is_pod(P) and copyable(P) and not is_reference(P) and is_pod(int[2][3]) {
    const int J = 10;
}
#else {
    #error "imported P traits"
}

#if not nothrow_assignable(NoAssign) and not nothrow_moveable(NoAssign) {
    const int K2 = 11;
}
#else {
    #error "NoAssign nothrow traits"
}

int main() {
    if A != 1 or B != 2 or C != 3 or D != 4 or E != 5 or F != 6 or G != 7 or H != 8 or I != 9 or J != 10 or K2 != 11 {
        return 1;
    }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        puts(c"predicates ok");
    }
    return 0;
}
