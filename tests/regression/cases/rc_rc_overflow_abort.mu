unit rc_rc_overflow_abort;

use std.rc;

int main() {
    // Layout mirrors internal RcInner<int> (strong, weak_refs, value). The non-atomic
    // strong count is already at UINT32_MAX, so copying the Rc must abort.
    uint[3] raw = [0xFFFFFFFFu, 2u, 0u];
    // SAFETY: raw is a stack control block matching RcInner<int> and never released.
    unsafe {
        Rc<int> first = Rc<int>.__from_inner((&raw[0]) as void*);
        Rc<int> second = first;
        return second.value();
    }
}
