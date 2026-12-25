unit task_large_local_array;

use cstd.stdio;
use std.fiber;

const int N = 14000;

int fill_array() {
    int[N] pad = [0];
    pad[0] = 1;
    pad[N - 1] = 3;
    return pad[0] + pad[N - 1];
}

int main() {
    FiberGroup group = new FiberGroup();
    group.spawn(lambda () => {
        int value = fill_array();
        if value != 4 { return; }
        // SAFETY: test-driver output through C stdio.
        unsafe { puts(c"large local array ok"); fflush(null); }
    });
    if group.join().is_err() { return 1; }
    return 0;
}
