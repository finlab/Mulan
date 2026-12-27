unit cancel_join_all_tools;

use cstd.stdio;
use std.fiber;
use std.rc;
use std.atomic;
use std.time;

extern int muc_rt_wait32(void* address, uint expected, long timeout_ns);
extern void muc_rt_wake32(void* address, int count);

unsafe uint cancel_gate;

int main() {
    Arc<Atomic<int>> caught = Arc<Atomic<int>>(Atomic<int>(0));
    Arc<Atomic<int>> children_done = Arc<Atomic<int>>(Atomic<int>(0));
    // SAFETY: test-owned atomics/gate/stdout only.
    unsafe {
        // Watchdog: if the cancel is ignored, release the children after 150 ms so the
        // test fails with a diagnostic instead of hanging.
        Fiber<int> watchdog = spawn<int>(lambda [] () => {
            sleep(Duration.from_milliseconds(150));
            // SAFETY: test-owned gate word.
            unsafe {
                cancel_gate = 1u;
                muc_rt_wake32((&cancel_gate) as void*, -1);
            }
            return 0;
        });
        Fiber<int> waiter = spawn<int>(lambda [caught, children_done] () => {
            Fiber<int>[] kids = new Fiber<int>[2];
            int i = 0;
            while i < 2 {
                kids[i] = spawn<int>(lambda [children_done] () => {
                    int s = 0;
                    // SAFETY: test-owned gate word.
                    unsafe { s = muc_rt_wait32((&cancel_gate) as void*, 0u, -1L); }
                    children_done.value().fetch_add(1, MemoryOrder.Release);
                    if s == 0 { return 1; }
                    return 2;
                });
                i += 1;
            }
            try {
                Result<int[], JoinError> r = join_all<int>(kids);
                if r.is_ok() { return 0; }
                return 0;
            } catch (InvalidOperationException e) {
                caught.value().store(1, MemoryOrder.Release);
                return 1;
            }
        });
        waiter.cancel();
        Result<int, JoinError> wr = waiter.join();
        if wr.is_err() {
            puts(c"waiter join error");
            return 1;
        }
        const int waiter_result = (move wr).unwrap();
        if waiter_result != 1 or caught.value().load(MemoryOrder.Acquire) != 1 {
            puts(c"join_all did not react to cancel");
            return 2;
        }
        // Release the detached children and let the watchdog finish.
        cancel_gate = 1u;
        muc_rt_wake32((&cancel_gate) as void*, -1);
        ulong spins = 0ul;
        while children_done.value().load(MemoryOrder.Acquire) < 2 and spins < 200000000ul {
            yield();
            spins += 1ul;
        }
        if children_done.value().load(MemoryOrder.Acquire) != 2 { return 3; }
        if watchdog.join().is_err() { return 4; }
    }
    // SAFETY: stdout only.
    unsafe { puts(c"cancel join_all ok"); }
    return 0;
}
