unit callable_ref_modes;

use cstd.stdio;

nocopy struct P { int v; }

type Reader = (const ref int) => int;
type Bumper = (ref int) => void;
type Pred = (const ref int) => bool;
type DPred = delegate (const ref int) => bool;
type DObs = delegate (const ref P) => int;
type DInc = delegate (ref int) => void;
type DObserver = (const ref P) => int;

struct Holder {
    Reader reader;
}

int read(const ref int x) { return x; }
void bump(ref int x) { x += 1; }
int value_of(const ref P p) { return p.v; }
int apply<T>(delegate (const ref T) => int f, T x) { return f(x); }

int main() {
    int v = 3;
    Reader r = read;
    if r(v) != 3 { return 1; }
    Bumper b = bump;
    b(v);
    if v != 4 { return 2; }

    Pred p = lambda (const ref int x) => x > 0;
    if not p(v) { return 3; }
    int bias = 2;
    DPred d = lambda [bias] (const ref int x) => x > bias;
    if not d(v) { return 4; }

    P payload = P(9);
    DObs o = lambda [bias] (const ref P x) => x.v + bias;
    if o(payload) != 11 { return 5; }
    DObserver os = value_of;
    if os(payload) != 9 { return 6; }
    DInc inc = lambda [bias] (ref int x) => { x += bias; };
    inc(v);
    if v != 6 { return 7; }

    Holder h = { read };
    if h.reader(v) != 6 { return 8; }
    if apply(read, v) != 6 { return 9; }
    if apply(lambda (const ref int x) => x * 2, v) != 12 { return 10; }
    if apply(lambda (const ref P x) => x.v, move payload) != 9 { return 11; }

    const int cv = 5;
    if not p(cv) { return 12; }

    // SAFETY: the test driver owns stdout.
    unsafe { puts(c"callable ref modes ok"); }
    return 0;
}
