unit promote_claims;

use cstd.stdio;

struct A {
    int x;
    int f() { return 1; }
    int g() { return 2; }
}

struct B {
    int y;
    int f() { return 3; }
    int h() { return 4; }
}

struct W {
    A a;
    B b;
    promote a{=a.f};
    promote b;
}

struct W2 {
    A a;
    int f;
    promote a{=this.f};
}

struct W3 {
    A a;
    int f;
    promote a{this.f, g};
}

struct W4 {
    A a;
    promote a{+x, -g};
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        W w = {};
        if w.f() != 1 { return 1; }
        if w.g() != 2 { return 2; }
        if w.h() != 4 { return 3; }
        W2 w2 = {};
        w2.f = 7;
        if w2.f != 7 { return 4; }
        if w2.g() != 2 { return 5; }
        W3 w3 = {};
        w3.f = 8;
        if w3.f != 8 { return 6; }
        if w3.g() != 2 { return 7; }
        W4 w4 = {};
        w4.x = 9;
        if w4.x != 9 { return 8; }
        if w4.f() != 1 { return 9; }
        puts(c"promote claims ok");
    }
    return 0;
}