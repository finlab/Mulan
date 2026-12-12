// numeric_join — R1/R2 numeric conversion and join rules
unit numeric_join;

use cstd.stdio;

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        // for i in 0..n with an isize bound joins int+isize to isize.
        isize n = 4;
        int sum = 0;
        for i in 0..n {
            sum += i as int;
        }
        if sum != 6 {
            puts(c"isize range");
            return 1;
        }

        // int + double joins to double.
        double d = 1 + 2.5;
        if d != 3.5 {
            puts(c"int double");
            return 2;
        }

        // long + isize joins to isize (pointer width preferred).
        long L = 100;
        isize s = 200;
        isize r = L + s;
        if r != 300 {
            puts(c"long isize");
            return 3;
        }

        // int -> isize is implicit.
        int x = 7;
        isize y = x;
        if y != 7 {
            puts(c"int to isize");
            return 4;
        }

        // for i in 0..(3 as long): join(int, long) = long, so the loop variable is 8 bytes.
        long lsum = 0;
        for i in 0..(3 as long) {
            if (sizeof(i) as int) != 8 {
                puts(c"long range width");
                return 5;
            }
            lsum += i;
        }
        if lsum != 3 {
            puts(c"long range sum");
            return 6;
        }
        puts(c"numeric join ok");
    }
    return 0;
}
