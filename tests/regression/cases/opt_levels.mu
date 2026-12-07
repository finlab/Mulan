unit opt_levels;

use cstd.stdio;

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { printf(c"opt ok\n"); }
    return 0;
}