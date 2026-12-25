unit taskgroup_escape;
use std.fiber;
int main() {
    FiberGroup group = new FiberGroup();
    para { { CancellationToken token = group.token(); } }
    return 0;
}
