unit exception_method;

use cstd.stdio;

const class Boom : Exception {
    Boom() { }
}

interface I {
    int f();
}

class A : I {
    A() { }
    int f() {
        // SAFETY: the test deliberately throws from a method.
        unsafe { throw new Boom(); }
    }
}

class B {
    B() { }
    int f() {
        // SAFETY: the test deliberately throws from a method.
        unsafe { throw new Boom(); }
    }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        A a = new A();
        int r = 0;
        try {
            r = a.f();
        } catch (Boom e) {
            r = 1;
        }

        B b = new B();
        try {
            r = r * 10 + b.f();
        } catch (Boom e) {
            r = r * 10 + 2;
        }
        printf(c"%d\n", r);
    }
    return 0;
}