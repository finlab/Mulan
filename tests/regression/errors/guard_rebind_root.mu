unit guard_rebind_root;

use std.sync;

// S16.1.R07: a guard variable keeps its original root.
int main() {
    Mutex<int> a = Mutex<int>(1);
    Mutex<int> b = Mutex<int>(2);
    MutexGuard<int> g = a.lock();
    g = b.lock();
    return g.value();
}
