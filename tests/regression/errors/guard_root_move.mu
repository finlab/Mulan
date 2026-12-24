unit guard_root_move;

use std.sync;

// S16.1.R07: the root of a live guard cannot be moved.
int main() {
    Mutex<int> m = Mutex<int>(1);
    MutexGuard<int> g = m.lock();
    Mutex<int> moved = move m;
    return g.value() + (moved.try_lock().is_some() as int);
}
