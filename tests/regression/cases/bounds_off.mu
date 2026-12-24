unit bounds_off;

use cstd.stdio;

// `--bounds=off` removes the subscript check (it is an explicit UB opt-out). The
// out-of-bounds row slot below stays inside the 2x3 allocation, so the observed
// value is the first element of the next row.
int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        int[][3] m = new int[2][3];
        m[0][0] = 0;
        m[0][1] = 1;
        m[0][2] = 2;
        m[1][0] = 3;
        m[1][1] = 4;
        m[1][2] = 5;
        printf(c"in-bounds=%d %d\n", m[1][2], m[0][0]);

        int caught = 0;
        int v = 0;
        try {
            v = m[0][3];
        } catch (IndexException e) {
            caught += 1;
        }
        if caught != 0 {
            puts(c"bounds check still active");
            return 1;
        }
        printf(c"out-of-bounds=%d\n", v);
        puts(c"bounds off ok");
    }
    return 0;
}
