unit issue479_bare_type_pattern;

use cstd.stdio;

interface I { int v() const; }
class A : I { public int v() const { return 1; } }
class B : I { public int v() const { return 2; } }

int main() {
    I x = new B();
    int r = match x {
        null: 0;
        B: 2;
        A: 1;
        else: -1;
    };
    // SAFETY: the test prints through C stdio.
    unsafe { printf(c"r=%d\n", r); }
    if r != 2 { return 1; }
    return 0;
}
