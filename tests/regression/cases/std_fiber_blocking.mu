unit std_fiber_blocking;

use cstd.stdio;
use std.fiber;
use std.rc;
use std.atomic;

const class BlockingBoom : Exception {
    public BlockingBoom() {
    }
}

int main() {
    // SAFETY: the test driver only writes stdout and reads its own atomics.
    unsafe {
        {
            Fiber<int> f = blocking<int>(lambda () => 40 + 2);
            Result<int, JoinError> r = f.join();
            if r.is_err() { puts(c"blocking join failed"); return 1; }
            if (move r).unwrap() != 42 { puts(c"wrong blocking value"); return 1; }
            puts(c"blocking value ok");
        }
        {
            int boom_flag = 1;
            Fiber<int> f = blocking<int>(lambda [boom_flag] () => {
                if boom_flag != 0 { throw new BlockingBoom(); }
                return 0;
            });
            Result<int, JoinError> r = f.join();
            if r.is_ok() { puts(c"blocking exception not captured"); return 1; }
            JoinError err = (move r).unwrap_error();
            if not err.has_exception() { return 1; }
            if err.exception_type_name() != "BlockingBoom" { puts(c"wrong blocking exception name"); return 1; }
            puts(c"blocking exception ok");
        }
        // cancel is a no-op for blocking jobs; the job still completes.
        {
            Arc<Atomic<int>> counter = Arc<Atomic<int>>(Atomic<int>(0));
            Fiber<int> f = blocking<int>(lambda [counter] () => {
                counter.value().fetch_add(1, MemoryOrder.Relaxed);
                return 3;
            });
            f.cancel();
            Result<int, JoinError> r = f.join();
            if r.is_err() { return 1; }
            if (move r).unwrap() != 3 { puts(c"blocking cancel changed result"); return 1; }
            if counter.value().load(MemoryOrder.Acquire) != 1 { return 1; }
            puts(c"blocking cancel ok");
        }
        // detach: fire and forget.
        {
            Arc<Atomic<int>> counter = Arc<Atomic<int>>(Atomic<int>(0));
            Fiber<int> f = blocking<int>(lambda [counter] () => {
                counter.value().fetch_add(1, MemoryOrder.Relaxed);
                return 0;
            });
            f.detach();
            ulong spins = 0ul;
            while counter.value().load(MemoryOrder.Acquire) == 0 and spins < 100000000ul {
                spins += 1ul;
            }
            if counter.value().load(MemoryOrder.Acquire) != 1 { puts(c"detached blocking job did not run"); return 1; }
            puts(c"blocking detach ok");
        }
        // unjoined last alias: destructor detaches the blocking job.
        {
            Arc<Atomic<int>> counter = Arc<Atomic<int>>(Atomic<int>(0));
            {
                Fiber<int> f = blocking<int>(lambda [counter] () => {
                    counter.value().fetch_add(1, MemoryOrder.Relaxed);
                    return 0;
                });
            }
            ulong spins = 0ul;
            while counter.value().load(MemoryOrder.Acquire) == 0 and spins < 100000000ul {
                spins += 2ul;
            }
            if counter.value().load(MemoryOrder.Acquire) != 1 { puts(c"dropped blocking job did not run"); return 1; }
            puts(c"blocking drop ok");
        }
    }
    return 0;
}
