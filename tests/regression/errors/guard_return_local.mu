unit guard_return_local;

use std.sync;

// S16.1.R07: a guard rooted in a function-local cannot escape by return.
MutexGuard<int> make_guard() {
    Mutex<int> m = Mutex<int>(1);
    MutexGuard<int> g = m.lock();
    return g;
}

int main() { return 0; }
