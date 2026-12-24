unit atomic_order_store;

use std.atomic;

int main() {
    Atomic<int> a = Atomic<int>(0);
    a.store(1, MemoryOrder.Acquire);
    return 0;
}
