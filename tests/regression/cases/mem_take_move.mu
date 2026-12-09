unit mem_take_move;

use cstd.stdio;
use std.mem;

int main() {
    int x = 7;
    int y = take(move x);
    x = 3;
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { printf(c"%d %d\n", y, x); }
    return 0;
}
