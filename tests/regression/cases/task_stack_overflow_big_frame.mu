unit task_stack_overflow_big_frame;

use cstd.stdio;
use std.fiber;

int big_frame_task() {
    int[100000] big = [0];
    big[99999] = 7;
    return big[99999];
}

int main() {
    FiberGroup group = new FiberGroup();
    group.spawn(lambda () => {
        int value = big_frame_task();
        // SAFETY: diagnostic stdout only.
        unsafe { printf(c"big value=%d\n", value); fflush(null); }
    });
    group.join();
    return 0;
}
