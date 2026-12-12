unit promote_generic_conflict;

use cstd.stdio;

struct A { int pad; int f() { return 1; } }
struct B { int pad; int f() { return 2; } }
struct W<T> { T t; A a; promote a; promote t; }
int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        W<B> bad = {};
        int value = bad.f();
        if value >= 0 { return 1; }
    }
    return 0;
}