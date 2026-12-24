unit thread_join_retry;

use cstd.stdio;
use std.thread;
use std.rc;
use std.atomic;

// Published pointer to main's JoinHandle; synchronized through `phase` (Release/Acquire).
unsafe void* g_self_handle;

int main() {
    Arc<Atomic<int>> phase = Arc<Atomic<int>>(Atomic<int>(0));
    JoinHandle<int> handle = spawn(lambda [phase] () => {
        while phase.value().load(MemoryOrder.Acquire) == 0 { }
        JoinHandle<int>* self = null;
        // SAFETY: main publishes g_self_handle (Release) before phase = 1 and keeps it alive.
        unsafe { self = g_self_handle as JoinHandle<int>*; }
        bool rejected = false;
        // SAFETY: self points to the live JoinHandle owned by main.
        unsafe {
            try {
                // Self-join must fail and leave the handle usable for main's later join.
                Result<int, JoinError> result = self->join();
                rejected = result.is_err();
            } catch (Exception error) {
                rejected = true;
            }
        }
        phase.value().store(2, MemoryOrder.Release);
        if rejected { return 7; }
        return 1;
    });
    // SAFETY: handle outlives the thread body and is published before phase = 1.
    unsafe { g_self_handle = (&handle) as void*; }
    phase.value().store(1, MemoryOrder.Release);
    while phase.value().load(MemoryOrder.Acquire) != 2 { }
    Result<int, JoinError> joined = handle.join();
    if joined.is_err() { return 2; }
    int value = (move joined).unwrap();
    if value != 7 { return 3; }
    // SAFETY: test driver writes only to stdout.
    unsafe { puts(c"thread join retry ok"); }
    return 0;
}
