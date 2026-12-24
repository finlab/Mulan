unit concurrent_stack_payload_not_sendable;
use std.concurrent;
use std.rc;
int main() {
    ConcurrentStack<Rc<int>> stack = new ConcurrentStack<Rc<int>>();
    return 0;
}
