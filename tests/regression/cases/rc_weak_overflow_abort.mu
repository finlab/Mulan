unit rc_weak_overflow_abort;

use std.rc;

int main() {
    // Layout mirrors internal RcInner<int> (strong, weak_refs, value): strong=1 with the
    // non-atomic weak count at UINT32_MAX. `downgrade` increments it and must abort.
    uint[3] raw = [1u, 0xFFFFFFFFu, 0u];
    // SAFETY: raw is a stack control block matching RcInner<int> and never released.
    unsafe {
        Rc<int> strong = Rc<int>.__from_inner((&raw[0]) as void*);
        Weak<int> downgraded = strong.downgrade();
        return 0;
    }
}
