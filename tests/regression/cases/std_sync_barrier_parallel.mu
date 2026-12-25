unit std_sync_barrier_parallel;

use std.sync;
use std.rc;
use std.atomic;
use std.fiber;

// Multi-generation barrier stress: four tasks pass three barrier phases per round; after
// the first barrier every participant's bit must be set (no premature release), and the
// mask reset is visible before the next round starts.
int main() {
    Arc<Barrier> first = Arc<Barrier>(Barrier(4));
    Arc<Barrier> second = Arc<Barrier>(Barrier(4));
    Arc<Barrier> third = Arc<Barrier>(Barrier(4));
    Arc<Atomic<int>> mask = Arc<Atomic<int>>(Atomic<int>(0));
    Arc<Atomic<int>> bad = Arc<Atomic<int>>(Atomic<int>(0));
    FiberGroup group = new FiberGroup();
    int id = 0;
    while id < 4 {
        group.spawn(lambda [first, second, third, mask, bad, id] () => {
            const int bit = 1 << id;
            int round = 0;
            while round < 100 {
                mask.value().fetch_or(bit, MemoryOrder.AcqRel);
                first.value().wait();
                if mask.value().load(MemoryOrder.Acquire) != 15 {
                    bad.value().store(1, MemoryOrder.Release);
                }
                second.value().wait();
                if id == 0 {
                    mask.value().store(0, MemoryOrder.Release);
                }
                third.value().wait();
                round += 1;
            }
        });
        id += 1;
    }
    if group.join().is_err() { return 1; }
    if bad.value().load(MemoryOrder.Acquire) != 0 { return 2; }
    return 0;
}
