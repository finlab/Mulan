unit std_fiber_handle;

use cstd.stdio;
use std.fiber;
use std.rc;
use std.atomic;

extern int muc_rt_wait32(void* address, uint expected, long timeout_ns);

const class FiberBoom : Exception {
    public FiberBoom() {
    }
}

unsafe uint wait_word;

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio and waits on its own word.
    unsafe {
    // join returns the task result.
    {
        auto f = spawn<int>(lambda () => 40 + 2);
        Result<int, JoinError> r = f.join();
        if r.is_err() { puts(c"join failed"); return 1; }
        const int v = (move r).unwrap();
        if v != 42 { puts(c"wrong value"); return 1; }
        puts(c"value ok");
    }
    // second join throws InvalidOperationException.
    {
        auto f = spawn<int>(lambda () => 7);
        if f.join().is_err() { return 1; }
        bool threw = false;
        try {
            const auto r2 = f.join();
            if r2.is_err() { return 1; }
        } catch (InvalidOperationException e) {
            threw = true;
        }
        if not threw { puts(c"second join did not throw"); return 1; }
        puts(c"second join throws");
    }
    // boundary exception -> Err(JoinError).
    {
        int boom_flag = 1;
        auto f = spawn<int>(lambda [boom_flag] () => {
            if boom_flag != 0 { throw new FiberBoom(); }
            return 0;
        });
        Result<int, JoinError> r = f.join();
        if r.is_ok() { puts(c"exception not captured"); return 1; }
        JoinError err = (move r).unwrap_error();
        if not err.has_exception() { return 1; }
        if err.exception_type_name() != "FiberBoom" { puts(c"wrong exception name"); return 1; }
        puts(c"exception ok");
    }
    // class handle: copy alias; is_finished false while blocked; cancel wakes wait with
    // MUC_WAIT_CANCELED (3).
    {
        auto f = spawn<int>(lambda () => {
            int status = 0;
            // SAFETY: test-driver word; the runtime wait hook takes this word address.
            status = muc_rt_wait32((&wait_word) as void*, 0u, -1L);
            return status;
        });
        Fiber<int> alias_f = f;
        if f.is_finished() { puts(c"finished too early"); return 1; }
        f.cancel();
        Result<int, JoinError> r = alias_f.join();
        if r.is_err() { return 1; }
        const int status = (move r).unwrap();
        if status != 3 { puts(c"cancel status wrong"); return 1; }
        puts(c"cancel ok");
    }
    // detach: fire and forget; the task still runs.
    {
        Arc<Atomic<int>> counter = Arc<Atomic<int>>(Atomic<int>(0));
        auto f = spawn<int>(lambda [counter] () => {
            counter.value().fetch_add(1, MemoryOrder.Relaxed);
            return 0;
        });
        f.detach();
        int spins = 0;
        while counter.value().load(MemoryOrder.Acquire) == 0 and spins < 1000000 {
            yield();
            spins += 1;
        }
        if counter.value().load(MemoryOrder.Acquire) != 1 { puts(c"detached task did not run"); return 1; }
        puts(c"detach ok");
    }
    // unjoined last alias: destructor requests cancel + detach without join.
    {
        Arc<Atomic<int>> counter = Arc<Atomic<int>>(Atomic<int>(0));
        {
            auto f = spawn<int>(lambda [counter] () => {
                counter.value().fetch_add(1, MemoryOrder.Relaxed);
                return 0;
            });
        }
        int spins = 0;
        while counter.value().load(MemoryOrder.Acquire) == 0 and spins < 1000000 {
            yield();
            spins += 1;
        }
        if counter.value().load(MemoryOrder.Acquire) != 1 { puts(c"dropped fiber did not run"); return 1; }
        puts(c"drop ok");
    }
    return 0;
    }
}
