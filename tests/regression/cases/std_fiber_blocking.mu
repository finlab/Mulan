unit std_fiber_blocking;

use cstd.stdio;
use std.fiber;
use std.rc;
use std.atomic;
use std.time;

extern int muc_rt_wait32(void* address, uint expected, long timeout_ns);
extern void muc_rt_wake32(void* address, int count);

unsafe uint blocking_word;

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
        // timeout over a blocking fiber: value when finished in time.
        {
            Fiber<int> f = blocking<int>(lambda () => 21);
            Result<Option<int>, JoinError> r = timeout<int>(f, Duration.from_seconds(5));
            if r.is_err() { puts(c"blocking timeout failed"); return 1; }
            Option<int> o = (move r).unwrap();
            if not o.is_some() { puts(c"blocking timeout missed value"); return 1; }
            if (move o).unwrap() != 21 { puts(c"blocking timeout wrong value"); return 1; }
            puts(c"blocking timeout ok");
        }
        // timeout over a blocking fiber: deadline passes first, the job still finishes later.
        {
            Arc<Atomic<int>> done = Arc<Atomic<int>>(Atomic<int>(0));
            Fiber<int> f = blocking<int>(lambda [done] () => {
                int status = 0;
                // SAFETY: test-driver word; the runtime wait hook takes this word address.
                status = muc_rt_wait32((&blocking_word) as void*, 0u, -1L);
                done.value().fetch_add(1, MemoryOrder.Relaxed);
                return status;
            });
            Result<Option<int>, JoinError> r = timeout<int>(f, Duration.from_milliseconds(20));
            if r.is_err() { puts(c"blocking timeout slow failed"); return 1; }
            Option<int> o = (move r).unwrap();
            if o.is_some() { puts(c"blocking timeout did not expire"); return 1; }
            // Wake the parked job and wait for the job record to finish before detaching;
            // waiting only on the body's own counter races the worker's result cleanup and
            // the debug allocator's exit leak check.
            blocking_word = 1u;
            muc_rt_wake32((&blocking_word) as void*, -1);
            ulong spins = 0ul;
            while not f.is_finished() and spins < 100000000ul {
                spins += 1ul;
            }
            if not f.is_finished() { puts(c"blocking timeout job lost"); return 1; }
            if done.value().load(MemoryOrder.Acquire) != 1 { puts(c"blocking timeout job lost"); return 1; }
            f.detach();
            puts(c"blocking timeout expired ok");
        }
    }
    return 0;
}
