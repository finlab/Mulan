unit atomic_order_cas_failure;

use std.atomic;

int main() {
    Atomic<int> a = Atomic<int>(0);
    int expected = 0;
    if a.compare_exchange(expected, 1, MemoryOrder.AcqRel, MemoryOrder.Release) { return 1; }
    return 0;
}
