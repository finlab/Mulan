unit division_release;

use cstd.stdio;

int divide(int x, int y) { return x / y; }

int main() {
    int caught = 0;
    try { int a = divide(10, 0); } catch (ArithmeticException e) { caught = caught + 1; }
    try { int b = divide(-2147483647 - 1, -1); } catch (ArithmeticException e) { caught = caught + 1; }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { printf(c"%d\n", caught); }
    return 0;
}
