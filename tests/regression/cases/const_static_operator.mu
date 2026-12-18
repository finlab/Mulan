unit const_static_operator;

use cstd.stdio;

struct S {
    int v;

    static S operator+(S a, S b) {
        return S(a.v + b.v);
    }

    static bool operator==(const ref S a, const ref S b) {
        return a.v == b.v;
    }
}

const S A = S(1);
const S B = S(2);

int main() {
    S a = S(3);
    S c = A + B;
    S d = A + a;
    S e = a + B;
    if c.v != 3 { return 1; }
    if d.v != 4 { return 2; }
    if e.v != 5 { return 3; }
    if A == B { return 4; }
    if A + a != d { return 5; }
    // SAFETY: the test driver owns stdout.
    unsafe { puts(c"const static operator ok"); }
    return 0;
}
