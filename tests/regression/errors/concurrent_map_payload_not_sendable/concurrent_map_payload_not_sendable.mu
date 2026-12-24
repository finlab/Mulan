unit concurrent_map_payload_not_sendable;
use std.concurrent;
use std.rc;
int main() {
    ConcurrentMap<int, Rc<int>> map = new ConcurrentMap<int, Rc<int>>();
    return 0;
}
