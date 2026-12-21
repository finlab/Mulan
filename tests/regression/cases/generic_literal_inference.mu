unit generic_literal_inference;

use cstd.stdio;

// An unsuffixed integer literal argument adapts to the type parameter bound by the
// other arguments, independent of argument order (01 S01.4.R03, 10 S10.4.R03.3).
T pick<T>(T a, T b) { return move a; }

T clamp_value<T>(T value, T lo, T hi) { return value; }

int main() {
    long x = 5;
    long a = pick(x, 2);
    long b = pick(2, x);
    long c = pick(1L, 2);
    long d = clamp_value(x, 0, 100);
    long e = pick(-2, x);
    int f = pick(3, 4);
    // SAFETY: probe driver prints through C stdio.
    unsafe {
        printf(c"a=%lld b=%lld c=%lld d=%lld e=%lld f=%d\n", a, b, c, d, e, f);
    }
    return 0;
}
