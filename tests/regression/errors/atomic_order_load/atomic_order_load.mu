unit atomic_order_load;

use std.atomic;

int main() {
    Atomic<int> a = Atomic<int>(0);
    return a.load(MemoryOrder.Release);
}
