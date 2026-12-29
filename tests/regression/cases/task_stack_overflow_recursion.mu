unit task_stack_overflow_recursion;

use cstd.stdio;
use std.fiber;

int recurse(int n) {
    int[400] pad = [0];
    pad[0] = n;
    return recurse(n + 1) + pad[0] * 0;
}

int main() {
    FiberGroup group = new FiberGroup();
    group.spawn(lambda () => {
        try {
            recurse(0);
            // SAFETY: diagnostic stdout only.
            unsafe { puts(c"not caught"); fflush(null); }
        } catch (StackOverflowException e) {
            // SAFETY: diagnostic stdout only.
            unsafe { puts(c"stack overflow caught"); fflush(null); }
        }
    });
    if group.join().is_err() { return 1; }
    return 0;
}
