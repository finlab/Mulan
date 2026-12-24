unit box_rc_capture_not_sendable;

use std.rc;
use std.task;

// sendable(Box<T>) iff sendable(T); Rc is not sendable, so Box<Rc<int>> cannot enter a task.
int main() {
    Box<Rc<int>> b = Box<Rc<int>>(Rc<int>(1));
    TaskGroup group = new TaskGroup();
    group.spawn(lambda [b] () => { int x = 0; });
    return 0;
}
