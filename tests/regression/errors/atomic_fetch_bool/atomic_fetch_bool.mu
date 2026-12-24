unit atomic_fetch_bool;

use std.atomic;

int main() {
    Atomic<bool> flag = Atomic<bool>(false);
    bool old = flag.fetch_add(true, MemoryOrder.Relaxed);
    return 0;
}
