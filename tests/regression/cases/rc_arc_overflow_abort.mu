unit rc_arc_overflow_abort;

use std.rc;

int main() {
    // Layout mirrors internal ArcInner<int> (strong, weak_refs, value). The strong count
    // starts at UINT32_MAX, so copying the Arc must overflow and abort.
    uint[3] raw = [0xFFFFFFFFu, 2u, 0u];
    // SAFETY: raw is a stack control block matching ArcInner<int> and never released.
    unsafe {
        Arc<int> first = Arc<int>.__from_inner((&raw[0]) as void*);
        Arc<int> second = first;
        return second.value();
    }
}
