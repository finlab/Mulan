unit div_zero_check;

use cstd.stdio;

// Integer division and remainder by zero, and MIN / -1, throw
// `ArithmeticException` in safe code instead of trapping. Divisor values come from
// `argc` so the optimizer cannot fold the branches away.
int main(int argc, char** argv) {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        int ten = 10;
        int zero = argc - 1;
        int minus_one = argc - 2;
        int min_int = -2147483647 - 1;
        int caught = 0;

        try {
            printf(c"%d\n", ten / zero);
        } catch (ArithmeticException e) {
            caught += 1;
        }
        try {
            printf(c"%d\n", ten % zero);
        } catch (ArithmeticException e) {
            caught += 1;
        }
        try {
            printf(c"%d\n", min_int / minus_one);
        } catch (ArithmeticException e) {
            caught += 1;
        }
        try {
            printf(c"%d\n", min_int % minus_one);
        } catch (ArithmeticException e) {
            caught += 1;
        }

        uint uzero = (argc - 1) as uint;
        uint u = 7u;
        try {
            printf(c"%u\n", u / uzero);
        } catch (ArithmeticException e) {
            caught += 1;
        }

        int acc = 100;
        try {
            acc /= zero;
            printf(c"unreachable\n");
        } catch (ArithmeticException e) {
            caught += 1;
        }

        if caught != 6 { printf(c"wrong catch count %d\n", caught); return 1; }
        printf(c"%d %d %d\n", ten / 3, ten % 3, ten / -3);
        int d = argc + 1;
        printf(c"%d %d\n", 100 / d, 100 % d);
    }
    return 0;
}
