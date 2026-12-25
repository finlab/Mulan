unit task_stack_overflow_recursion;

use cstd.stdio;
use std.task;

int recurse(int n) {
    int[400] pad = [0];
    pad[0] = n;
    return recurse(n + 1) + pad[0] * 0;
}

int main() {
    TaskGroup group = new TaskGroup();
    group.spawn(lambda () => { recurse(0); });
    group.join();
    return 0;
}
