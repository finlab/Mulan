unit rc_weak_arc_overflow_abort;

use std.rc;

int main() {
    // Weak count already at UINT32_MAX: copying the WeakArc must overflow the atomic
    // weak counter and abort.
    uint[3] raw = [1u, 0xFFFFFFFFu, 0u];
    // SAFETY: raw is a stack control block matching ArcInner<int> and never released.
    unsafe {
        WeakArc<int> first = WeakArc<int>.__from_inner((&raw[0]) as void*);
        WeakArc<int> second = first;
        return 0;
    }
}
