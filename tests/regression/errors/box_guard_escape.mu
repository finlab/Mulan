unit box_guard_escape;

use std.sync;

// Storing a guard in Box does not bypass sync guard root binding/escape checks.
Box<MutexGuard<int>> escape() {
    Mutex<int> m = Mutex<int>(1);
    MutexGuard<int> g = m.lock();
    return Box<MutexGuard<int>>(move g);
}

int main() { return 0; }
