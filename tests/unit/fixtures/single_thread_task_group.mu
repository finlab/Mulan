unit single_thread_task_group;

use std.fiber;

int main() {
    FiberGroup group = new FiberGroup();
    group.spawn(lambda () => { });
    if group.join().is_err() { return 1; }
    return 0;
}
