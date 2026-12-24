unit atomic_order_fence;

use std.atomic;

int main() {
    // SAFETY: no address precondition; used only to exercise the order check.
    unsafe { atomic_fence(MemoryOrder.Relaxed); }
    return 0;
}
