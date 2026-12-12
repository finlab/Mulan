unit promote_extension_excluded;

use cstd.stdio;

struct A {
    int x;
    int f() { return 1; }
    int g() { return 2; }
}

struct W {
    A a;
    promote a{-f};
}

extend W {
    int f() { return 3; }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        W w = {};
        if w.f() != 3 { return 1; }
        if w.g() != 2 { return 2; }
        puts(c"promote extension excluded ok");
    }
    return 0;
}