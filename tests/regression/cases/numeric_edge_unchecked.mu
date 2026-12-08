unit numeric_edge_unchecked;

use cstd.stdio;

// `--overflow=off` drops signed overflow and shift checks. In-range arithmetic
// must behave exactly as before; out-of-range operations become UB.
int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        double d = 41.9;
        int n = 3;
        printf(c"%d %d\n", d as int, 1 << n);
    }
    return 0;
}
