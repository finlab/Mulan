unit task_spawn_capture_not_sendable;
use std.task;
use std.rc;
int main() {
    Rc<int> value = Rc<int>(1);
    TaskGroup group = new TaskGroup();
    group.spawn(lambda [value] () => { int x = value.value(); });
    return 0;
}
