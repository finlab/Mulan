unit task_spawn_ref_capture;
use std.task;
int main() {
    int x = 0;
    TaskGroup group = new TaskGroup();
    group.spawn(lambda [ref x] () => { x += 1; });
    return 0;
}
