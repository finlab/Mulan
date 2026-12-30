unit std_thread_core;

use std.thread;
use std.rc;
use std.atomic;
use std.sync;

unsafe int dropped_thread_errors;

void note_thread_drop() {
    // SAFETY: test-driver counter read by the main thread after join.
    unsafe { dropped_thread_errors += 1; }
}

int thread_drop_count() {
    // SAFETY: test-driver counter.
    unsafe { return dropped_thread_errors; }
}

const class ThreadBoom : Exception {
    public ThreadBoom() {
    }
    ~ThreadBoom() {
        note_thread_drop();
    }
}

int main() {
    // Value result, identity, and is_finished after join.
    {
        ThreadId main_id = current_id();
        Thread<ulong> handle = spawn(lambda () => current_id().value());
        Result<ulong, JoinError> result = handle.join();
        if result.is_err() { return 1; }
        if not handle.is_finished() { return 2; }
        ulong child_id = (move result).unwrap();
        if child_id == main_id.value() { return 3; }
    }

    // String result and Arc result cross the thread boundary.
    {
        Thread<String> handle = spawn(lambda () => "worker");
        Result<String, JoinError> result = handle.join();
        if result.is_err() { return 4; }
        if (move result).unwrap() != "worker" { return 5; }
    }
    {
        Arc<int> value = Arc<int>(17);
        Thread<Arc<int>> handle = spawn(lambda [value] () => value);
        Result<Arc<int>, JoinError> result = handle.join();
        if result.is_err() { return 6; }
        Arc<int> got = (move result).unwrap();
        // Outer `value` and the returned `got` each own one strong reference.
        if got.value() != 17 or got.strong_count() != 2 { return 7; }
    }

    // Uncaught thread exception is captured in JoinError and released with it.
    {
        Thread<int> handle = spawn(lambda () => {
            throw new ThreadBoom();
            return 0;
        });
        Result<int, JoinError> result = handle.join();
        if result.is_ok() { return 8; }
        JoinError error = result.unwrap_error();
        if not error.has_exception() { return 19; }
        if error.exception_type_name() != "ThreadBoom" { return 20; }
        if error.describe() != "thread join failed: uncaught ThreadBoom" { return 21; }
        if f"{error}" != error.describe() { return 22; }
        if thread_drop_count() != 0 { return 9; }
    }
    if thread_drop_count() != 1 { return 10 + thread_drop_count(); }

    JoinError empty_error = new JoinError();
    if empty_error.has_exception() or empty_error.exception_type_name() != "" { return 23; }
    if empty_error.describe() != "thread join failed" or f"{empty_error}" != "thread join failed" { return 24; }

    // A thread body can use para and blocking sync primitives.
    {
        Thread<int> handle = spawn(lambda () => {
            int[2] parts = para {
                { 20 }
                { 22 }
            };
            return parts[0] + parts[1];
        });
        Result<int, JoinError> result = handle.join();
        if result.is_err() { return 11; }
        if (move result).unwrap() != 42 { return 12; }
    }
    {
        Arc<Mutex<int>> state = Arc<Mutex<int>>(Mutex<int>(0));
        Arc<Condvar> cv = Arc<Condvar>(Condvar());
        Arc<Atomic<int>> woken = Arc<Atomic<int>>(Atomic<int>(0));
        Thread<int> handle = spawn(lambda [state, cv, woken] () => {
            MutexGuard<int> g = state.value().lock();
            while g.value() == 0 {
                g = cv.value().wait(g);
            }
            woken.value().store(1, MemoryOrder.Release);
            return g.value();
        });
        {
            MutexGuard<int> g = state.value().lock();
            g.value() = 7;
            cv.value().notify_all();
        }
        Result<int, JoinError> result = handle.join();
        if result.is_err() { return 13; }
        if (move result).unwrap() != 7 { return 14; }
        if woken.value().load(MemoryOrder.Acquire) != 1 { return 15; }
    }

    // Two OS threads share an atomic counter.
    {
        Arc<Atomic<int>> counter = Arc<Atomic<int>>(Atomic<int>(0));
        Thread<int> first = spawn(lambda [counter] () => {
            int i = 0;
            while i < 500 {
                counter.value().fetch_add(1, MemoryOrder.Relaxed);
                i += 1;
            }
            return 0;
        });
        Thread<int> second = spawn(lambda [counter] () => {
            int i = 0;
            while i < 500 {
                counter.value().fetch_add(1, MemoryOrder.Relaxed);
                i += 1;
            }
            return 0;
        });
        if first.join().is_err() { return 16; }
        if second.join().is_err() { return 17; }
        if counter.value().load(MemoryOrder.Acquire) != 1000 { return 18; }
    }

    return 0;
}
