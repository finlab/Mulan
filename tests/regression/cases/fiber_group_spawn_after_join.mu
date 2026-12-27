unit fiber_group_spawn_after_join;

use std.fiber;

int main() {
    FiberGroup group = new FiberGroup();
    group.spawn(lambda () => { });
    Result<Void, FiberGroupError> first = group.join();
    if first.is_err() { return 1; }
    bool rejected = false;
    try {
        group.spawn(lambda () => { });
    } catch (InvalidOperationException e) {
        rejected = true;
    }
    if not rejected { return 2; }
    bool spawned_null = __task_group_spawn(null, lambda () => { });
    if spawned_null { return 3; }
    return 0;
}
