unit if_sizeof_anonymous_union;

use cstd.stdio;

struct S {
    union {
        int i;
        byte[8] raw;
    };
    int tag;
}

#if sizeof(S) == 12 {
    const int A = 1;
}
#else {
    const int A = 0;
}

int main() {
    if A != 1 {
        return 1;
    }
    S s = {};
    if sizeof(s) as int != 12 {
        return 2;
    }
    // SAFETY: the test writes to stdout only.
    unsafe { printf(c"anonymous union sizeof ok\n"); }
    return 0;
}
