unit ctor_catch_fields;

use cstd.stdio;

const class Boom : Exception {
    Boom() { }
}

class C {
    String tag;
    int n;
    C() {
        tag = "hello";
        n = 42;
        try {
            // SAFETY: the test deliberately throws inside a constructor.
            unsafe { throw new Boom(); }
        } catch (Exception ex) { }
    }
}

struct S {
    String tag;
    int n;
    S() {
        tag = "world";
        n = 7;
        try {
            // SAFETY: the test deliberately throws inside a constructor.
            unsafe { throw new Boom(); }
        } catch (Exception ex) { }
    }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        C c = new C();
        if c.tag.length() != 5 or c.n != 42 { puts(c"class"); return 1; }
        S s = S();
        if s.tag.length() != 5 or s.n != 7 { puts(c"struct"); return 2; }
        puts(c"ctor catch fields ok");
    }
    return 0;
}