unit para_parallel;

use cstd.stdio;

struct S {
    int v;
    int read() const { return v; }
}

int square(int x) { return x * x; }

int main() {
    int a = 5;
    int[3] r = para { { square(a) } { square(a + 1) } { square(a + 2) } };
    if r[0] != 25 or r[1] != 36 or r[2] != 49 { return 1; }

    S s = {3};
    int[2] rs = para { { s.read() } { s.read() + a } };
    if rs[0] != 3 or rs[1] != 8 { return 2; }

    int[1] one = para { { a } };
    if one[0] != 5 { return 3; }

    bool caught = false;
    try {
        para {
            { throw InvalidOperationException(); }
            { a + 1; }
        }
    } catch (Exception e) {
        caught = true;
    }
    if not caught { return 4; }

    int[2] nested = para {
        { para { { a } { a + 1 } }[1] }
        { para { { a + 2 } { a + 3 } }[0] }
    };
    if nested[0] != 6 or nested[1] != 7 { return 5; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"para parallel ok"); }
    return 0;
}
