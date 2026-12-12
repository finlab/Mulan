unit anon_union_ctor;

use cstd.stdio;

struct S {
    union {
        int i;
        float f;
    };
    int x;

    S(int v) {
        x = v;
        i = v + 1;
    }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        S s = S(4);
        if s.x != 4 { puts(c"anon union ctor x"); return 1; }
        if s.i != 5 { puts(c"anon union ctor i"); return 2; }
        S zero = {};
        if zero.i != 0 { puts(c"anon union zero"); return 3; }
        puts(c"anon union ctor ok");
    }
    return 0;
}
