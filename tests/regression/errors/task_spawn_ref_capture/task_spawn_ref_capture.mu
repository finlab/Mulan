unit task_spawn_ref_capture;
use std.fiber;
int main() {
    int x = 0;
    FiberGroup group = new FiberGroup();
    group.spawn(lambda [ref x] () => { x += 1; });
    return 0;
}
