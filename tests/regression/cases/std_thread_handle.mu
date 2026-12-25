unit std_thread_handle;

use cstd.stdio;
use std.thread;
use std.rc;
use std.atomic;

const class ThreadBoom : Exception {
    public ThreadBoom() {
    }
}

int main() {
    // SAFETY: the test driver only writes stdout and reads its own atomics.
    unsafe {
        // Options: name + stack size; Thread is a class alias handle with name()/id().
        {
            Arc<Atomic<ulong>> observed = Arc<Atomic<ulong>>(Atomic<ulong>(0));
            ThreadOptions opts = ThreadOptions();
            opts.name = "worker-a";
            opts.stack_size = 64 * 1024;
            Thread<int> t = std.thread.spawn<int>(opts, lambda [observed] () => {
                observed.value().store(current_id().value(), MemoryOrder.Release);
                return 5;
            });
            if t.name() != "worker-a" { puts(c"name mismatch"); return 1; }
            ulong spins = 0;
            while observed.value().load(MemoryOrder.Acquire) == 0 and spins < 100000000ul { spins += 1ul; }
            ThreadId tid = t.id();
            if tid.value() != observed.value().load(MemoryOrder.Acquire) { puts(c"id mismatch"); return 1; }
            Result<int, JoinError> r = t.join();
            if r.is_err() { return 1; }
            if (move r).unwrap() != 5 { puts(c"wrong result"); return 1; }
            puts(c"options ok");
        }
        // class alias: second join through the alias throws.
        {
            Thread<int> t = std.thread.spawn<int>(lambda () => 9);
            Thread<int> alias_t = t;
            if t.join().is_err() { return 1; }
            bool threw = false;
            try {
                Result<int, JoinError> r2 = alias_t.join();
                if r2.is_err() { return 1; }
            } catch (InvalidOperationException e) {
                threw = true;
            }
            if not threw { puts(c"second join did not throw"); return 1; }
            puts(c"alias ok");
        }
        // boundary exception -> Err(JoinError).
        {
            int boom_flag = 1;
            Thread<int> t = std.thread.spawn<int>(lambda [boom_flag] () => {
                if boom_flag != 0 { throw new ThreadBoom(); }
                return 0;
            });
            Result<int, JoinError> r = t.join();
            if r.is_ok() { puts(c"exception not captured"); return 1; }
            JoinError err = (move r).unwrap_error();
            if not err.has_exception() { return 1; }
            if err.exception_type_name() != "ThreadBoom" { puts(c"wrong exception name"); return 1; }
            puts(c"exception ok");
        }
        // detach: fire and forget.
        {
            Arc<Atomic<int>> counter = Arc<Atomic<int>>(Atomic<int>(0));
            Thread<int> t = std.thread.spawn<int>(lambda [counter] () => {
                counter.value().fetch_add(1, MemoryOrder.Relaxed);
                return 0;
            });
            t.detach();
            ulong spins = 0ul;
            while counter.value().load(MemoryOrder.Acquire) == 0 and spins < 100000000ul { spins += 1ul; }
            if counter.value().load(MemoryOrder.Acquire) != 1 { puts(c"detached thread did not run"); return 1; }
            puts(c"detach ok");
        }
        // default options name is empty.
        {
            Thread<int> t = std.thread.spawn<int>(lambda () => 1);
            if t.name() != "" { puts(c"default name not empty"); return 1; }
            if t.join().is_err() { return 1; }
            puts(c"default name ok");
        }
    }
    return 0;
}
