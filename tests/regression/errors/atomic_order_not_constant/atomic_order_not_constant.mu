unit atomic_order_not_constant;

use std.atomic;

int main() {
    Atomic<int> a = Atomic<int>(0);
    MemoryOrder order = MemoryOrder.Relaxed;
    return a.load(order);
}
