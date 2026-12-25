unit task_spawn_capture_not_sendable;
use std.fiber;
use std.rc;
int main() {
    Rc<int> value = Rc<int>(1);
    FiberGroup group = new FiberGroup();
    group.spawn(lambda [value] () => { int x = value.value(); });
    return 0;
}
