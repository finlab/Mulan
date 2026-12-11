unit iface_diamond_default;

use cstd.stdio;

// The shared ancestor default is collected once through both paths.
interface I0 { int f() { return 1; } }
interface A : I0 { }
interface B : I0 { }

struct S : A, B { byte _; }

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        S s = {};
        if s.f() != 1 { puts(c"diamond default failed"); return 1; }
        puts(c"iface diamond default ok");
    }
    return 0;
}
