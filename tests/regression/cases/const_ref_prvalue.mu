unit const_ref_prvalue;

use cstd.stdio;

struct P { int v; }

struct W {
    int v;
    W(int x) { v = x; }
    implicit W(P p) { v = p.v + 10; }
}

struct A {
    int v;
    A(int x) { v = x; }
    static bool operator==(const ref A left, const ref A right) { return left.v == right.v; }
}

class Box {
    int v;
    Box(int x) { v = x; }
    int read() const { return v; }
}

int read_p(const ref P p) { return p.v; }
int read_w(const ref W w) { return w.v; }
int negate(const ref int x) { return -x; }
int box_value(const ref Box b) { return b.read(); }
const ref int identity(const ref int x) { return x; }

int pick(const ref int x) { return 10 + x; }
int pick(move int x) { return 20 + x; }

int twice<T>(const ref T x) { return (x as int) * 2; }

type Reader = (const ref int) => int;
type PReader = (const ref P) => int;

int main() {
    if read_p(P(7)) != 7 { return 1; }
    if negate(5) != -5 { return 2; }
    if read_w(P(3)) != 13 { return 3; }
    if box_value(new Box(7)) != 7 { return 4; }
    if identity(5) != 5 { return 5; }
    if not (A(1) == A(1)) { return 6; }
    if A(1) == A(2) { return 7; }

    int a = 4;
    if pick(a) != 14 { return 8; }
    if pick(9) != 29 { return 9; }
    if pick(move a) != 24 { return 10; }

    // A `move x` offer bound to `const ref` does not move from x.
    int b = 5;
    if negate(move b) != -5 { return 11; }
    if b != 5 { return 12; }

    if twice(7) != 14 { return 13; }
    if twice(b) != 10 { return 14; }
    if twice(move b) != 10 { return 15; }
    if b != 5 { return 16; }

    Reader r = lambda (const ref int x) => x + 1;
    if r(9) != 10 { return 17; }
    PReader pr = lambda (const ref P p) => p.v + 1;
    if pr(P(2)) != 3 { return 18; }

    // SAFETY: the test driver owns stdout.
    unsafe { puts(c"const ref prvalue ok"); }
    return 0;
}
