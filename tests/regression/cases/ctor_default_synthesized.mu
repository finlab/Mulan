unit ctor_default_synthesized;

use cstd.stdio;

// A type that declares default member initializers but no constructor of its own
// gets a synthesized zero-argument constructor applying those initializers.

struct Plain {
    public const int x = 7;
    public int y;
}

class NoCtor {
public:
    const int n = 5;

    int get() const { return n; }
}

struct Boxed<T> {
    public const int n = 2;
    public T v;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Plain a = Plain();
        if a.x != 7 { puts(c"struct declaration"); return 1; }

        Plain b = Plain();
        if b.x != 7 { puts(c"explicit struct construction"); return 2; }

        NoCtor c = new NoCtor;
        if c.get() != 5 { puts(c"class default member initializer"); return 3; }

        Boxed<int> g = Boxed<int>();
        if g.n != 2 { puts(c"generic instance default member initializer"); return 4; }

        puts(c"default ctor ok");
    }
    return 0;
}

