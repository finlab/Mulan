unit exception_basic;

use cstd.stdio;

const class MyError : Exception {
    const int code;

    MyError(int c) : code(c) { }
}

int f(int x) {
    if x < 0 {
        // SAFETY: the test deliberately throws to exercise catch dispatch.
        unsafe { throw new MyError(x); }
    }
    return x;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        try {
            int v = f(-7);
            printf(c"no %d\n", v);
        } catch (MyError e) {
            printf(c"%d\n", e.code);
        }
    }
    return 0;
}