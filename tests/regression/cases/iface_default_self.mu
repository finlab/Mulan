unit iface_default_self;

use cstd.stdio;
use std.string;

interface IVal {
    int core();
    Self self_val() { return this; }
    bool same_core(Self o) { return this.core() == o.core(); }
    Self dup(Self x) { return x; }
}

struct S1 : IVal {
    int v;
    String tag;
    int core() { return v; }
}

class C1 : IVal {
    int v;
    C1(int k) { v = k; }
    int core() { return v; }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        S1 s = {};
        s.v = 3;
        s.tag = "s";
        S1 copy = s.self_val();
        printf(c"struct %d %s\n", copy.v, copy.tag.cstr());

        S1 other = {};
        other.v = 3;
        printf(c"same %d\n", s.same_core(other));
        other.v = 4;
        printf(c"diff %d\n", s.same_core(other));
        S1 dup = s.dup(other);
        printf(c"dup %d\n", dup.v);

        C1 c = new C1(7);
        C1 d = c.self_val();
        printf(c"class %d\n", d.v);
        C1 e = new C1(7);
        printf(c"class same %d\n", c.same_core(e));
        C1 f = c.dup(e);
        printf(c"class dup %d\n", f.v);
    }
    return 0;
}
