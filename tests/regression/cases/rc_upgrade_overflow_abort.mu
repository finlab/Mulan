unit rc_upgrade_overflow_abort;

use std.rc;

int main() {
    // Strong count at UINT32_MAX: WeakArc::upgrade would increment past the 32-bit limit
    // and must abort instead of wrapping to zero.
    uint[3] raw = [0xFFFFFFFFu, 2u, 0u];
    // SAFETY: raw is a stack control block matching ArcInner<int> and never released.
    unsafe {
        WeakArc<int> handle_weak = WeakArc<int>.__from_inner((&raw[0]) as void*);
        Option<Arc<int>> upgraded = handle_weak.upgrade();
        if upgraded.is_some() { return 1; }
        return 0;
    }
}
