unit atomic_cas_expected_non_lvalue;

use std.atomic;

int main() {
    Atomic<int> a = Atomic<int>(0);
    if a.compare_exchange(0, 1, MemoryOrder.AcqRel, MemoryOrder.Acquire) { return 1; }
    return 0;
}
