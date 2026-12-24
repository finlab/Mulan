unit std_sync_parallel;

use std.sync;
use std.rc;
use std.atomic;

int main() {
    // Mutex mutual exclusion across four tasks.
    {
        Arc<Mutex<int>> counter = Arc<Mutex<int>>(Mutex<int>(0));
        para {
            {
                int i = 0;
                while i < 500 {
                    MutexGuard<int> g = counter.value().lock();
                    g.value() = g.value() + 1;
                    i += 1;
                }
            }
            {
                int i = 0;
                while i < 500 {
                    MutexGuard<int> g = counter.value().lock();
                    g.value() = g.value() + 1;
                    i += 1;
                }
            }
            {
                int i = 0;
                while i < 500 {
                    MutexGuard<int> g = counter.value().lock();
                    g.value() = g.value() + 1;
                    i += 1;
                }
            }
            {
                int i = 0;
                while i < 500 {
                    MutexGuard<int> g = counter.value().lock();
                    g.value() = g.value() + 1;
                    i += 1;
                }
            }
        }
        {
            MutexGuard<int> g = counter.value().lock();
            if g.value() != 2000 { return 1; }
        }
    }

    // Condvar handoff between two tasks.
    {
        Arc<Mutex<int>> state = Arc<Mutex<int>>(Mutex<int>(0));
        Arc<Condvar> cv = Arc<Condvar>(Condvar());
        Arc<Atomic<int>> got = Arc<Atomic<int>>(Atomic<int>(0));
        para {
            {
                MutexGuard<int> g = state.value().lock();
                while g.value() == 0 {
                    g = cv.value().wait(g);
                }
                got.value().store(g.value(), MemoryOrder.Relaxed);
            }
            {
                MutexGuard<int> g = state.value().lock();
                g.value() = 1;
                cv.value().notify_one();
            }
        }
        {
            MutexGuard<int> g = state.value().lock();
            if g.value() != 1 { return 2; }
            if got.value().load(MemoryOrder.Acquire) != 1 { return 3; }
        }
    }

    // Condvar notify_all releases multiple waiters.
    {
        Arc<Mutex<int>> state = Arc<Mutex<int>>(Mutex<int>(0));
        Arc<Condvar> cv = Arc<Condvar>(Condvar());
        Arc<Atomic<int>> woken = Arc<Atomic<int>>(Atomic<int>(0));
        para {
            {
                MutexGuard<int> g = state.value().lock();
                while g.value() == 0 {
                    g = cv.value().wait(g);
                }
                woken.value().fetch_add(1, MemoryOrder.Relaxed);
            }
            {
                MutexGuard<int> g = state.value().lock();
                while g.value() == 0 {
                    g = cv.value().wait(g);
                }
                woken.value().fetch_add(1, MemoryOrder.Relaxed);
            }
            {
                MutexGuard<int> g = state.value().lock();
                while g.value() == 0 {
                    g = cv.value().wait(g);
                }
                woken.value().fetch_add(1, MemoryOrder.Relaxed);
            }
            {
                MutexGuard<int> g = state.value().lock();
                g.value() = 1;
                cv.value().notify_all();
            }
        }
        if woken.value().load(MemoryOrder.Acquire) != 3 { return 4; }
    }

    // Once runs the body once across tasks.
    {
        Arc<Once> once = Arc<Once>(Once());
        Arc<Atomic<int>> runs = Arc<Atomic<int>>(Atomic<int>(0));
        para {
            {
                once.value().call_once(lambda [runs] () => {
                    runs.value().fetch_add(1, MemoryOrder.Relaxed);
                });
            }
            {
                once.value().call_once(lambda [runs] () => {
                    runs.value().fetch_add(1, MemoryOrder.Relaxed);
                });
            }
            {
                once.value().call_once(lambda [runs] () => {
                    runs.value().fetch_add(1, MemoryOrder.Relaxed);
                });
            }
        }
        if not once.value().is_done() or runs.value().load(MemoryOrder.Acquire) != 1 {
            return 5;
        }
    }

    // Barrier releases all parties and is reusable.
    {
        Arc<Barrier> barrier = Arc<Barrier>(Barrier(3));
        Arc<Atomic<int>> passed = Arc<Atomic<int>>(Atomic<int>(0));
        para {
            {
                barrier.value().wait();
                passed.value().fetch_add(1, MemoryOrder.Relaxed);
                barrier.value().wait();
                passed.value().fetch_add(1, MemoryOrder.Relaxed);
            }
            {
                barrier.value().wait();
                passed.value().fetch_add(1, MemoryOrder.Relaxed);
                barrier.value().wait();
                passed.value().fetch_add(1, MemoryOrder.Relaxed);
            }
            {
                barrier.value().wait();
                passed.value().fetch_add(1, MemoryOrder.Relaxed);
                barrier.value().wait();
                passed.value().fetch_add(1, MemoryOrder.Relaxed);
            }
        }
        if passed.value().load(MemoryOrder.Acquire) != 6 { return 6; }
    }

    // Semaphore limits concurrent entry to one.
    {
        Arc<Semaphore> sem = Arc<Semaphore>(Semaphore(1));
        Arc<Atomic<int>> inside = Arc<Atomic<int>>(Atomic<int>(0));
        Arc<Atomic<int>> max_seen = Arc<Atomic<int>>(Atomic<int>(0));
        para {
            {
                int i = 0;
                while i < 100 {
                    sem.value().acquire();
                    int now = inside.value().fetch_add(1, MemoryOrder.AcqRel) + 1;
                    if now > max_seen.value().load(MemoryOrder.Relaxed) {
                        max_seen.value().store(now, MemoryOrder.Relaxed);
                    }
                    inside.value().fetch_sub(1, MemoryOrder.Acquire);
                    sem.value().release();
                    i += 1;
                }
            }
            {
                int i = 0;
                while i < 100 {
                    sem.value().acquire();
                    int now = inside.value().fetch_add(1, MemoryOrder.AcqRel) + 1;
                    if now > max_seen.value().load(MemoryOrder.Relaxed) {
                        max_seen.value().store(now, MemoryOrder.Relaxed);
                    }
                    inside.value().fetch_sub(1, MemoryOrder.Acquire);
                    sem.value().release();
                    i += 1;
                }
            }
        }
        if max_seen.value().load(MemoryOrder.Acquire) != 1 { return 7; }
    }

    // RwLock shared reads and exclusive writes across tasks.
    {
        Arc<RwLock<int>> rw = Arc<RwLock<int>>(RwLock<int>(0));
        Arc<Atomic<int>> bad = Arc<Atomic<int>>(Atomic<int>(0));
        para {
            {
                int i = 0;
                while i < 200 {
                    RwLockReadGuard<int> g = rw.value().read();
                    if g.value() < 0 { bad.value().store(1, MemoryOrder.Relaxed); }
                    i += 1;
                }
            }
            {
                int i = 0;
                while i < 200 {
                    RwLockWriteGuard<int> g = rw.value().write();
                    g.value() = g.value() + 1;
                    i += 1;
                }
            }
        }
        {
            RwLockReadGuard<int> g = rw.value().read();
            if bad.value().load(MemoryOrder.Acquire) != 0 { return 8; }
            if g.value() != 200 { return 9; }
        }
    }

    // SpinLock across tasks (busy-wait, no runtime wait hook).
    {
        Arc<SpinLock<int>> spin = Arc<SpinLock<int>>(SpinLock<int>(0));
        para {
            {
                int i = 0;
                while i < 200 {
                    SpinLockGuard<int> g = spin.value().lock();
                    g.value() = g.value() + 1;
                    i += 1;
                }
            }
            {
                int i = 0;
                while i < 200 {
                    SpinLockGuard<int> g = spin.value().lock();
                    g.value() = g.value() + 1;
                    i += 1;
                }
            }
        }
        {
            SpinLockGuard<int> g = spin.value().lock();
            if g.value() != 400 { return 10; }
        }
    }

    return 0;
}
