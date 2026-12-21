unit issue448_extension_overload;

use cstd.stdio;

interface I { int value() const; }

struct S : I {
    public int v;
    public int value() const { return v; }
}

extend I {
    int tag() const { return 1; }
    int tag(int x) const { return x + 2; }
}

int main() {
    S s = {3};
    // SAFETY: the test prints through C stdio.
    unsafe { printf(c"a=%d b=%d\n", s.tag(), s.tag(4)); }
    return 0;
}
