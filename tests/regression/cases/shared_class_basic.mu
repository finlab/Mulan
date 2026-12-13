unit shared_class_basic;

use cstd.stdio;

shared class C {
public:
    const int v;
    C(int x) : v(x) { }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        C c = new C(7);
        if c.v != 7 { puts(c"shared class field failed"); return 1; }
        puts(c"shared class basic ok");
    }
    return 0;
}
