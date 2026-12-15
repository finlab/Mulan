unit class_array_copy;

use cstd.stdio;

unsafe int live;

class C {
    int v;
    C(int x) {
        v = x;
        // SAFETY: the test driver owns this counter.
        unsafe { live += 1; }
    }
    ~C() {
        // SAFETY: the test driver owns this counter.
        unsafe { live -= 1; }
    }
    int get() { return v; }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        C[2] a = [];
        a[0] = new C(1);
        a[1] = new C(2);
        C[2] b = [];
        for i in 0..2 { b[i] = a[i]; }
        a[0] = null;
        if b[0].get() != 1 { puts(c"array copy value fail"); return 1; }
        b[0] = null;
        if live != 1 { puts(c"array rc fail"); return 1; }
        puts(c"array copy ok");
    }
    return 0;
}