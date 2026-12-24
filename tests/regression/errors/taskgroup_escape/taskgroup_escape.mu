unit taskgroup_escape;
use std.task;
int main() {
    TaskGroup group = new TaskGroup();
    para { { CancellationToken token = group.token(); } }
    return 0;
}
