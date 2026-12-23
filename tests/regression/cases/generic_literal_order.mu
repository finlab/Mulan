// generic_literal_order — unsuffixed integer literals adapt to a type parameter bound by a
// non-literal argument in either order, even when same-name where overloads compete.
unit generic_literal_order;

use cstd.stdio;

T pick<T>(T a, T b) where T: long { return a; }
T pick<T>(T a, T b) where T: double { return a; }

int main() {
    long x = 5;
    long a = pick(2, x);
    long b = pick(x, 2);
    long c = pick(1L, 2);
    if a != 2 or b != 5 or c != 1 { return 1; }
    // SAFETY: the regression driver writes to stdout through C stdio.
    unsafe { puts(c"generic literal order ok"); }
    return 0;
}
