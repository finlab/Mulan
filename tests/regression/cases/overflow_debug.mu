unit overflow_debug;

use cstd.stdio;

int add_one(int x) { return x + 1; }
int negate(int x) { return -x; }
int shift_left(int x, int n) { return x << n; }

int main() {
    int caught = 0;
    try { int a = add_one(2147483647); } catch (ArithmeticException e) { caught = caught + 1; }
    try { int b = negate(-2147483647 - 1); } catch (ArithmeticException e) { caught = caught + 1; }
    try { int c = shift_left(1, 40); } catch (ArithmeticException e) { caught = caught + 1; }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { printf(c"%d\n", caught); }
    return 0;
}
