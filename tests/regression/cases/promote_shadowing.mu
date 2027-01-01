unit promote_shadowing;

use cstd.stdio;

interface I {
    int m() { return 10; }
}

struct A {
    int x;
    int f() { return 1; }
    int g() { return 2; }
    int m() { return 3; }
}

struct W {
    A a;
    promote a;
    int f() { return 100; }
}

struct W2 : I {
    A a;
    promote a;
}

struct W3 {
    A a;
    int x;
    promote all a;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        W w = {};
        if w.f() != 100 { return 1; }
        if w.a.f() != 1 { return 2; }
        if w.g() != 2 { return 3; }

        W2 w2 = {};
        if w2.m() != 10 { return 4; }
        if w2.a.m() != 3 { return 5; }

        W3 w3 = {};
        w3.x = 5;
        w3.a.x = 9;
        if w3.x != 5 { return 6; }
        if w3.a.x != 9 { return 7; }
        if w3.f() != 1 { return 8; }
        puts(c"promote shadowing ok");
    }
    return 0;
}
