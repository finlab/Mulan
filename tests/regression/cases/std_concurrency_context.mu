unit std_concurrency_context;

use std.thread;
use std.fiber;
use std.atomic;
use std.rc;

extern ulong muc_task_current_id();
extern void* muc_task_current();

ulong current_context_id() {
    // SAFETY: read-only runtime context query.
    unsafe { return muc_task_current_id(); }
}

bool has_context() {
    // SAFETY: read-only runtime context query.
    unsafe { return muc_task_current() != null; }
}

int main() {
    // Initialize the runtime with a real task before observing the main root context.
    Arc<Atomic<ulong>> first_task_id = Arc<Atomic<ulong>>(Atomic<ulong>(0ul));
    FiberGroup group = new FiberGroup();
    group.spawn(lambda [first_task_id] () => {
        first_task_id.value().store(current_context_id(), MemoryOrder.Release);
    });
    if group.join().is_err() { return 1; }
    if first_task_id.value().load(MemoryOrder.Acquire) < 2ul { return 2; }
    // Main runs in root task id 1 once the runtime is initialized.
    if current_context_id() != 1ul { return 3; }
    if not has_context() { return 4; }

    // Each std.thread roots its own context with a distinct non-zero id.
    Arc<Atomic<ulong>> first_thread_id = Arc<Atomic<ulong>>(Atomic<ulong>(0ul));
    Arc<Atomic<ulong>> second_thread_id = Arc<Atomic<ulong>>(Atomic<ulong>(0ul));
    Thread<int> first = std.thread.spawn(lambda [first_thread_id] () => {
        if not has_context() { return 1; }
        first_thread_id.value().store(current_context_id(), MemoryOrder.Release);
        return 0;
    });
    Thread<int> second = std.thread.spawn(lambda [second_thread_id] () => {
        if not has_context() { return 1; }
        second_thread_id.value().store(current_context_id(), MemoryOrder.Release);
        return 0;
    });
    Result<int, JoinError> first_result = first.join();
    if first_result.is_err() { return 5; }
    Result<int, JoinError> second_result = second.join();
    if second_result.is_err() { return 6; }
    ulong first_id = first_thread_id.value().load(MemoryOrder.Acquire);
    ulong second_id = second_thread_id.value().load(MemoryOrder.Acquire);
    if first_id < 2ul or second_id < 2ul { return 7; }
    if first_id == second_id { return 8; }
    if current_context_id() != 1ul { return 9; }
    return 0;
}
