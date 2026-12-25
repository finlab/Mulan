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
    group.spawn(lambda () => { recurse(0); });
    group.join();
    return 0;
}
