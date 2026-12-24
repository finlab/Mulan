unit thread_spawn_variable_capture_not_sendable;
use std.thread;
use std.rc;
int main() {
    Rc<int> value = Rc<int>(1);
    auto body = lambda [value] () => value.value();
    JoinHandle<int> handle = spawn(body);
    return 0;
}
