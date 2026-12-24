unit atomic_fetch_pointer;

use std.atomic;

int main() {
    Atomic<int*> pointer = Atomic<int*>(null);
    int* old = pointer.fetch_add(null, MemoryOrder.Relaxed);
    return 0;
}
