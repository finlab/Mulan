unit numeric_edge_check;

use cstd.stdio;

// Invalid shift counts and out-of-range float-to-int conversions are UB in raw
// hardware terms; the current spec defines them as `ArithmeticException` in safe code.
int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        int n = -1;
        int b = 0;
        try {
            b = 1 << n;
            printf(c"no throw %d\n", b);
            return 1;
        } catch (ArithmeticException e) {
            b = -1;
        }
        if b != -1 { puts(c"shift escape"); return 2; }

        double big = 1.0e30;
        int a = 0;
        try {
            a = big as int;
            printf(c"no throw %d\n", a);
            return 3;
        } catch (ArithmeticException e) {
            a = -1;
        }
        if a != -1 { puts(c"cast escape"); return 4; }

        double nan = 0.0 / 0.0;
        int c = 0;
        try {
            c = nan as int;
            printf(c"no throw %d\n", c);
            return 5;
        } catch (ArithmeticException e) {
            c = -2;
        }
        if c != -2 { puts(c"nan escape"); return 6; }
        puts(c"numeric edge ok");
    }
    return 0;
}
