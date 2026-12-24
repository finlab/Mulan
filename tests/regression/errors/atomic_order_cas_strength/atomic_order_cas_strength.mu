unit atomic_order_cas_strength;

use std.atomic;

int main() {
    Atomic<int> a = Atomic<int>(0);
    int expected = 0;
    if a.compare_exchange(expected, 1, MemoryOrder.Acquire, MemoryOrder.SeqCst) { return 1; }
    return 0;
}
