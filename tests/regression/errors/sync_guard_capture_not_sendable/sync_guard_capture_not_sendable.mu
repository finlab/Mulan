unit sync_guard_capture_not_sendable;

use std.sync;

int main() {
    Mutex<int> m = Mutex<int>(1);
    MutexGuard<int> g = m.lock();
    int[1] r = para {
        { g.value() }
    };
    return r[0];
}
