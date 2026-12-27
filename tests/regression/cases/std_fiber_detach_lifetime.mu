unit std_fiber_detach_lifetime;

use cstd.stdio;
use std.fiber;
use std.thread;
use std.rc;
use std.atomic;
use std.time;

extern int muc_rt_wait32(void* address, uint expected, long timeout_ns);
extern void muc_rt_wake32(void* address, int count);

unsafe uint gate_task;
unsafe uint gate_block;
unsafe uint gate_thread;

// Result handle whose last release runs the destructor and bumps a shared counter: proves
// that a detached/dropped fiber result is destroyed exactly once, after the body finished
// writing it (the result cell is kept alive by the task closure, not by the handle object).
shared class Tracker {
private:
    Arc<Atomic<int>> counter;

public:
    public Tracker(Arc<Atomic<int>> counter_arg) {
        counter = counter_arg;
    }

    public ~Tracker() {
        counter.value().fetch_add(1, MemoryOrder.Relaxed);
    }
}

int main() {
    // SAFETY: the test driver only writes stdout and waits on its own words.
    unsafe {
        // 1. task detach: the result cell outlives the handle's reference.
        {
            Arc<Atomic<int>> destroyed = Arc<Atomic<int>>(Atomic<int>(0));
            Arc<Atomic<int>> ran = Arc<Atomic<int>>(Atomic<int>(0));
            {
                Fiber<Tracker> f = std.fiber.spawn<Tracker>(lambda [destroyed, ran] () => {
                    int status = 0;
                    // SAFETY: test-driver word; the runtime wait hook takes this word address.
                    status = muc_rt_wait32((&gate_task) as void*, 0u, -1L);
                    ran.value().fetch_add(1, MemoryOrder.Relaxed);
                    return new Tracker(destroyed);
                });
                Fiber<Tracker> alias = f;
                f.detach();
            }
            if ran.value().load(MemoryOrder.Acquire) != 0 { puts(c"task ran too early"); return 1; }
            gate_task = 1u;
            muc_rt_wake32((&gate_task) as void*, -1);
            ulong spins = 0ul;
            while destroyed.value().load(MemoryOrder.Acquire) == 0 and spins < 100000000ul {
                yield();
                spins += 1ul;
            }
            if ran.value().load(MemoryOrder.Acquire) != 1 { puts(c"detached task did not finish"); return 1; }
            if destroyed.value().load(MemoryOrder.Acquire) != 1 { puts(c"detached result not destroyed once"); return 1; }
            puts(c"detach lifetime ok");
        }
        // 2. last alias dropped without join: cancel + detach, result destroyed once.
        {
            gate_task = 0u;
            Arc<Atomic<int>> destroyed = Arc<Atomic<int>>(Atomic<int>(0));
            {
                Fiber<Tracker> f = std.fiber.spawn<Tracker>(lambda [destroyed] () => {
                    int status = 0;
                    // SAFETY: test-driver word; the runtime wait hook takes this word address.
                    status = muc_rt_wait32((&gate_task) as void*, 0u, -1L);
                    return new Tracker(destroyed);
                });
            }
            ulong spins = 0ul;
            while destroyed.value().load(MemoryOrder.Acquire) == 0 and spins < 100000000ul {
                yield();
                spins += 1ul;
            }
            if destroyed.value().load(MemoryOrder.Acquire) != 1 { puts(c"dropped result not destroyed once"); return 1; }
            puts(c"drop lifetime ok");
        }
        // 3. blocking offload fiber: detach + drop, the worker keeps the cell alive and the
        //    result is destroyed once the job finishes.
        {
            gate_block = 0u;
            Arc<Atomic<int>> destroyed = Arc<Atomic<int>>(Atomic<int>(0));
            {
                Fiber<Tracker> f = std.fiber.blocking<Tracker>(lambda [destroyed] () => {
                    int status = 0;
                    // SAFETY: test-driver word; the runtime wait hook takes this word address.
                    status = muc_rt_wait32((&gate_block) as void*, 0u, -1L);
                    return new Tracker(destroyed);
                });
                f.detach();
            }
            if destroyed.value().load(MemoryOrder.Acquire) != 0 { puts(c"blocking job finished early"); return 1; }
            gate_block = 1u;
            muc_rt_wake32((&gate_block) as void*, -1);
            ulong spins = 0ul;
            while destroyed.value().load(MemoryOrder.Acquire) == 0 and spins < 100000000ul {
                yield();
                spins += 1ul;
            }
            if destroyed.value().load(MemoryOrder.Acquire) != 1 { puts(c"blocking result not destroyed once"); return 1; }
            puts(c"blocking detach lifetime ok");
        }
        // 4. OS thread: detach + drop while the thread is still running.
        {
            gate_thread = 0u;
            Arc<Atomic<int>> destroyed = Arc<Atomic<int>>(Atomic<int>(0));
            {
                Thread<Tracker> t = std.thread.spawn<Tracker>(lambda [destroyed] () => {
                    int status = 0;
                    // SAFETY: test-driver word; the runtime wait hook takes this word address.
                    status = muc_rt_wait32((&gate_thread) as void*, 0u, -1L);
                    return new Tracker(destroyed);
                });
                t.detach();
            }
            if destroyed.value().load(MemoryOrder.Acquire) != 0 { puts(c"thread finished early"); return 1; }
            gate_thread = 1u;
            muc_rt_wake32((&gate_thread) as void*, -1);
            ulong spins = 0ul;
            while destroyed.value().load(MemoryOrder.Acquire) == 0 and spins < 100000000ul {
                yield();
                spins += 1ul;
            }
            if destroyed.value().load(MemoryOrder.Acquire) != 1 { puts(c"thread result not destroyed once"); return 1; }
            puts(c"thread detach lifetime ok");
        }
    }
    // Detached tasks/threads finish tearing down their runtime records and closure
    // allocations just after the result is destroyed; let them settle before main returns
    // so the debug allocator leak check at exit does not observe still-running teardown.
    sleep(Duration.from_milliseconds(100));
    return 0;
}
