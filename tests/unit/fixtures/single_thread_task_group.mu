unit single_thread_task_group;

use std.task;

int main() {
    TaskGroup group = new TaskGroup();
    group.spawn(lambda () => { });
    if group.join().is_err() { return 1; }
    return 0;
}
