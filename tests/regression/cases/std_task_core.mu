unit std_task_core;

use std.fiber;
use std.rc;
use std.atomic;

unsafe int dropped_errors;

void note_drop() {
    // SAFETY: test-driver counter shared with the main thread after join.
    unsafe { dropped_errors += 1; }
}

int drop_count() {
    // SAFETY: test-driver counter.
    unsafe { return dropped_errors; }
}

const class TaskBoom : Exception {
    public TaskBoom() {
    }
    ~TaskBoom() {
        note_drop();
    }
}

const class TaskBang : Exception {
    public TaskBang() {
    }
    ~TaskBang() {
        note_drop();
    }
}

int main() {
    // Concurrent work in a FiberGroup.
    {
        Arc<Atomic<int>> counter = Arc<Atomic<int>>(Atomic<int>(0));
        FiberGroup group = new FiberGroup();
        group.spawn(lambda [counter] () => {
            int i = 0;
            while i < 300 {
                counter.value().fetch_add(1, MemoryOrder.Relaxed);
                i += 1;
            }
        });
        group.spawn(lambda [counter] () => {
            int i = 0;
            while i < 300 {
                counter.value().fetch_add(1, MemoryOrder.Relaxed);
                i += 1;
            }
        });
        group.spawn(lambda [counter] () => {
            int i = 0;
            while i < 300 {
                counter.value().fetch_add(1, MemoryOrder.Relaxed);
                i += 1;
            }
        });
        Result<Void, FiberGroupError> result = group.join();
        if result.is_err() { return 1; }
        if counter.value().load(MemoryOrder.Acquire) != 900 { return 2; }
    }

    // Exceptions are aggregated into FiberGroupError and payloads live until it is dropped.
    {
        FiberGroup group = new FiberGroup();
        group.spawn(lambda () => { throw new TaskBoom(); });
        group.spawn(lambda () => { throw new TaskBang(); });
        group.spawn(lambda () => { yield(); });
        Result<Void, FiberGroupError> result = group.join();
        if result.is_ok() { return 3; }
        FiberGroupError error = result.unwrap_error();
        if error.is_empty() or error.length() != 2 { return 12; }
        const String first_name = error.exception_type_name(0);
        const String second_name = error.exception_type_name(1);
        if first_name != "TaskBoom" and first_name != "TaskBang" { return 13; }
        if second_name != "TaskBoom" and second_name != "TaskBang" { return 14; }
        if first_name == second_name { return 15; }
        if error.describe() != f"task group failed: 2 uncaught exceptions (first: {first_name})" { return 16; }
        if f"{error}" != error.describe() { return 17; }
        try {
            const String bad = error.exception_type_name(2);
            return 18;
        } catch (IndexException e) {
        }
        if drop_count() != 0 { return 4; }
    }
    if drop_count() != 2 { return 10 + drop_count(); }

    FiberGroupError empty_error = new FiberGroupError();
    if not empty_error.is_empty() or empty_error.length() != 0 { return 19; }
    if empty_error.describe() != "task group failed" or f"{empty_error}" != "task group failed" { return 20; }
    try {
        const String bad = empty_error.exception_type_name(0);
        return 21;
    } catch (IndexException e) {
    }

    // Cooperative cancellation shares state through CancellationToken copies.
    {
        FiberGroup group = new FiberGroup();
        CancellationToken token = group.token();
        if token.is_cancelled() { return 5; }
        Arc<Atomic<int>> saw_cancel = Arc<Atomic<int>>(Atomic<int>(0));
        group.spawn(lambda [token, saw_cancel] () => {
            while not token.is_cancelled() {
                yield();
            }
            saw_cancel.value().store(1, MemoryOrder.Release);
        });
        group.cancel();
        if not token.is_cancelled() { return 6; }
        Result<Void, FiberGroupError> result = group.join();
        if result.is_err() { return 7; }
        if saw_cancel.value().load(MemoryOrder.Acquire) != 1 { return 8; }
    }

    // Nested FiberGroup inside a spawned task.
    {
        Arc<Atomic<int>> nested = Arc<Atomic<int>>(Atomic<int>(0));
        FiberGroup outer = new FiberGroup();
        outer.spawn(lambda [nested] () => {
            FiberGroup inner = new FiberGroup();
            inner.spawn(lambda [nested] () => {
                nested.value().fetch_add(1, MemoryOrder.Relaxed);
            });
            if inner.join().is_err() {
                nested.value().store(100, MemoryOrder.Relaxed);
            }
        });
        Result<Void, FiberGroupError> result = outer.join();
        if result.is_err() { return 9; }
        if nested.value().load(MemoryOrder.Acquire) != 1 { return 11; }
    }

    yield();
    return 0;
}
