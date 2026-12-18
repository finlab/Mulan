unit default_member_init_managed;

use cstd.stdio;

struct S {
    const String name = "0123456789abcdefghij";
}

struct T {
    const int[] values = [1, 2, 3];
}

class C {
    int v;
    C() { v = 0; }
    const String name = "x";
}

struct N {
    const String name = "x";
    const int n = 3;
}

int main() {
    S s = S();
    if s.name.length() != 20 { return 1; }
    T t = T();
    if t.values.length() != 3 or t.values[2] != 3 { return 2; }
    C c = new C();
    if c.name.length() != 1 { return 3; }
    S z = {};
    if z.name.length() != 20 { return 4; }
    N n = { n = 4 };
    if n.name.length() != 1 or n.n != 4 { return 5; }
    // SAFETY: the test driver owns stdout.
    unsafe { puts(c"default member init managed ok"); }
    return 0;
}
