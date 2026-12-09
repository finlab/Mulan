unit overload_free;

use cstd.stdio;

// Overloads are selected by argument type and value category: an lvalue binds the
// `const ref` overload, `move x` binds the `move` overload, and exact type matches beat
// conversions (S06.3.R01).

struct S {
    int v;
    S(int x) { v = x; }
    S(const ref S o) { v = o.v; }
    void operator=(const ref S o) { v = o.v; }
    S(move S o) { v = o.v; o.v = -1; }
    void operator=(move S o) { v = o.v; o.v = -1; }
    ~S() { }
}

int take(const ref S s) { return s.v; }
int take(move S s) { return s.v + 100; }

int by_value(S s) { return s.v; }
int by_value(int x) { return x; }

int pick(ref S s) { return s.v + 10; }
int pick(const ref S s) { return s.v + 20; }

int main() {
    S a = S(1);
    int x = take(a);
    int y = take(move a);
    S b = S(2);
    int z = by_value(7);
    int w = by_value(b);
    int r = pick(b);
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { printf(c"%d %d %d %d %d\n", x, y, z, w, r); }
    return 0;
}
