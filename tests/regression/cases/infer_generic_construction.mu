// infer_generic_construction — generic class `new` and bare generic struct construction
// expressions infer their type arguments from constructor/field arguments before any
// expected outer type, so overload selection sees the argument-derived instance.
unit infer_generic_construction;

use cstd.stdio;

class Box<T> {
    T v;
    Box(T x) { v = x; }
}

int pick(Box<int> b) { return 1; }
int pick(Box<double> b) { return 2; }

struct Pair<A, B> {
    A a;
    B b;
}

int pair_kind(Pair<int, int> p) { return 1; }
int pair_kind(Pair<double, double> p) { return 2; }

int main() {
    if pick(new Box(7)) != 1 { return 1; }
    if pick(new Box(2.5)) != 2 { return 2; }
    if pair_kind(Pair(3, 9)) != 1 { return 3; }
    if pair_kind(Pair(1.5, 2.5)) != 2 { return 4; }
    // SAFETY: the regression driver writes to stdout through C stdio.
    unsafe { puts(c"infer generic construction ok"); }
    return 0;
}
