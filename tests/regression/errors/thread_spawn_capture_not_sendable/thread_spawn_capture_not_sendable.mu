unit thread_spawn_capture_not_sendable;
use std.thread;
use std.rc;
int main() {
    Rc<int> value = Rc<int>(1);
    JoinHandle<int> handle = spawn(lambda [value] () => value.value());
    return 0;
}
