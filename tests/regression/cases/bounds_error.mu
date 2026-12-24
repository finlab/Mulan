unit bounds_error;

use cstd.stdio;

// The compiler emits bounds checks for managed sequences (`T[]` and rows of `T[][N]`): a
// violation throws `IndexException` carrying the failing operation.
int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        int[] s = new int[3];
        s[0] = 10;
        int caught = 0;
        try {
            s[3] = 1;
        } catch (IndexException e) {
            caught += 1;
        }
        try {
            int v = s[-1];
            printf(c"no throw %d\n", v);
            return 1;
        } catch (IndexException e) {
            caught += 1;
        }

        int[][3] m = new int[2][3];
        try {
            m[1][3] = 1;
        } catch (IndexException e) {
            caught += 1;
        }

        if caught != 3 { puts(c"bounds fail"); return 2; }
        puts(c"bounds ok");
    }
    return 0;
}
