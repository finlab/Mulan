unit issue477_487_generic_defaults;

use cstd.stdio;

interface I { int value() const; }
struct S : I { public int v; public int value() const { return v; } }

extend I {
    U pick<U>(U fallback, int extra = 2) const { return fallback; }
}

T id<T>(T x, int extra = 2) { return x; }

int main() {
    S s = {3};
    int x = s.pick<int>(7);
    int y = id(5);
    // SAFETY: the test prints through C stdio.
    unsafe { printf(c"x=%d y=%d\n", x, y); }
    if x != 7 or y != 5 { return 1; }
    return 0;
}
