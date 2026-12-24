unit mem_helpers;

use cstd.stdio;
use std.mem;

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        int[] a = new int[4];
        int[] b = new int[4];
        fill<int>(b, 3);
        copy<int>(a, b);
        printf(c"%d %d %d %d\n", a[0], a[1], a[2], a[3]);

        int[] small = new int[2];
        int caught = 0;
        try {
            copy<int>(small, a);
        } catch (IndexException e) {
            caught = 1;
        }
        printf(c"caught=%d\n", caught);

        printf(c"%ld %ld %ld %ld\n", align_up(5, 4), align_up(8, 8),
               align_up(0, 16), align_up(17, 16));
        try {
            isize x = align_up(5, 3);
            printf(c"no throw %d\n", x);
        } catch (InvalidOperationException e) {
            printf(c"bad align\n");
        }
    }
    return 0;
}

