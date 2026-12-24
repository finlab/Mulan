unit guard_root_reassign;

use std.sync;
use std.rc;

// S16.1.R07: a guard from a borrowed view binds the Arc root; reassigning the root while
// the guard is alive is rejected.
int main() {
    Arc<Mutex<int>> a = Arc<Mutex<int>>(Mutex<int>(1));
    MutexGuard<int> g = a.value().lock();
    a = Arc<Mutex<int>>(Mutex<int>(2));
    return g.value();
}
