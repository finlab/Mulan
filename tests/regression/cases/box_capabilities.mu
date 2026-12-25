unit box_capabilities;

use cstd.stdio;
use std.rc;
use std.fiber;
use std.atomic;
use std.sync;

// 13 S13.2.R01.7: sendable(Box<T>) iff sendable(T); shareable(Box<T>) iff shareable(T).
// Box<T> is a move-only value; Arc<Box<T>> only exposes const ref Box<T> (read-only), while
// mutation needs exclusive ownership or a lock around Box<T>.
int main() {
    Arc<Box<int>> bag = Arc<Box<int>>(Box<int>(5));
    if bag.value().value() != 5 { return 1; }

    Arc<Mutex<Box<int>>> locked = Arc<Mutex<Box<int>>>(Mutex<Box<int>>(Box<int>(0)));
    int locked_value = locked.value().with(lambda (ref Box<int> b) => {
        return b.with(lambda (ref int x) => { x += 10; return x; });
    });
    if locked_value != 10 { return 2; }

    Arc<Atomic<int>> seen = Arc<Atomic<int>>(Atomic<int>(0));
    Box<int> moved = Box<int>(7);
    FiberGroup group = new FiberGroup();
    group.spawn(lambda [moved, seen] () => {
        moved.with(lambda (ref int x) => { x += 1; return x; });
        seen.value().store(moved.value(), MemoryOrder.Release);
    });
    if group.join().is_err() { return 3; }
    if seen.value().load(MemoryOrder.Acquire) != 8 { return 4; }

    // SAFETY: test driver only writes stdout.
    unsafe { puts(c"box capabilities ok"); }
    return 0;
}
