unit std_sync_core;

use std.sync;

int main() {
    // Mutex: lock/try_lock/with, value access through guards, release on scope exit.
    {
        Mutex<int> m = Mutex<int>(1);
        {
            MutexGuard<int> g = m.lock();
            g.value() = g.value() + 1;
        }
        int v = m.with(lambda (ref int x) => x * 10);
        if v != 20 { return 1; }
        Option<MutexGuard<int>> tg = m.try_lock();
        if tg.is_none() { return 2; }
        if m.try_lock().is_some() { return 3; }
        {
            MutexGuard<int> g = (move tg).unwrap();
            if g.value() != 2 { return 4; }
        }
        Option<MutexGuard<int>> again = m.try_lock();
        if again.is_none() { return 5; }
    }

    // Mutex with() mutates the payload; move assignment releases the old lock.
    {
        Mutex<int> m = Mutex<int>(10);
        int r = m.with(lambda (ref int x) => {
            x = x + 5;
            return x;
        });
        if r != 15 { return 6; }
        MutexGuard<int> a = m.lock();
        if a.value() != 15 { return 7; }
        MutexGuard<int> b = move a;
        if b.value() != 15 { return 8; }
        // b still holds the lock; a was moved from and must not release it.
        if m.try_lock().is_some() { return 9; }
    }

    // Guard destructor releases the lock during exception unwinding.
    {
        Mutex<int> m = Mutex<int>(3);
        bool caught = false;
        try {
            MutexGuard<int> g = m.lock();
            throw InvalidOperationException();
        } catch (InvalidOperationException error) {
            caught = true;
        }
        if not caught { return 10; }
        Option<MutexGuard<int>> again = m.try_lock();
        if again.is_none() { return 11; }
        {
            MutexGuard<int> g = (move again).unwrap();
            if g.value() != 3 { return 12; }
        }
    }

    // SpinLock: same surface, busy-wait implementation.
    {
        SpinLock<int> s = SpinLock<int>(4);
        {
            SpinLockGuard<int> sg = s.lock();
            sg.value() = sg.value() + 1;
        }
        if s.with(lambda (ref int x) => x) != 5 { return 13; }
        Option<SpinLockGuard<int>> held = s.try_lock();
        if held.is_none() { return 14; }
        if s.try_lock().is_some() { return 15; }
        {
            SpinLockGuard<int> sg = (move held).unwrap();
            if sg.value() != 5 { return 16; }
        }
        Option<SpinLockGuard<int>> free = s.try_lock();
        if free.is_none() { return 17; }
    }

    // RwLock: shared reads, exclusive writes, try_* failures while busy.
    {
        RwLock<int> rw = RwLock<int>(7);
        {
            RwLockReadGuard<int> rg = rw.read();
            if rg.value() != 7 { return 18; }
            if rw.try_write().is_some() { return 19; }
        }
        {
            RwLockWriteGuard<int> wg = rw.write();
            wg.value() = 8;
            if rw.try_read().is_some() { return 20; }
            if rw.try_write().is_some() { return 21; }
        }
        if rw.read().value() != 8 { return 22; }

        Option<RwLockReadGuard<int>> r1 = rw.try_read();
        if r1.is_none() { return 23; }
        RwLockReadGuard<int> a = (move r1).unwrap();
        Option<RwLockReadGuard<int>> r2 = rw.try_read();
        if r2.is_none() { return 24; }
        RwLockReadGuard<int> b = (move r2).unwrap();
        if a.value() != 8 or b.value() != 8 { return 25; }
        a = move b;
        if a.value() != 8 { return 26; }
        if rw.try_write().is_some() { return 27; }
        Option<RwLockWriteGuard<int>> wg2 = rw.try_write();
        if wg2.is_some() { return 28; }
    }
    {
        RwLock<int> rw = RwLock<int>(2);
        Option<RwLockWriteGuard<int>> w = rw.try_write();
        if w.is_none() { return 29; }
        {
            RwLockWriteGuard<int> g = (move w).unwrap();
            g.value() = 5;
            if rw.try_read().is_some() { return 30; }
        }
        RwLockReadGuard<int> rg = rw.read();
        if rg.value() != 5 { return 31; }
    }

    // Condvar: notify without waiters is harmless.
    {
        Condvar cv = Condvar();
        cv.notify_one();
        cv.notify_all();
    }

    // Once: runs once, exception resets state so later callers retry.
    {
        Once once = Once();
        int calls = 0;
        bool first_failed = false;
        try {
            once.call_once(lambda [ref calls] () => {
                calls = calls + 1;
                throw InvalidOperationException();
            });
        } catch (InvalidOperationException error) {
            first_failed = true;
        }
        if not first_failed { return 32; }
        if once.is_done() { return 33; }
        once.call_once(lambda [ref calls] () => {
            calls = calls + 1;
        });
        if not once.is_done() { return 34; }
        if calls != 2 { return 35; }
        once.call_once(lambda [ref calls] () => {
            calls = calls + 1;
        });
        if calls != 2 { return 36; }
    }

    // Barrier: single party passes immediately, generations are reusable.
    {
        Barrier b = Barrier(1);
        b.wait();
        b.wait();
        b.wait();
        bool caught = false;
        try {
            Barrier bad = Barrier(0);
        } catch (InvalidOperationException error) {
            caught = true;
        }
        if not caught { return 37; }
    }

    // Semaphore: count accounting and argument validation.
    {
        Semaphore s = Semaphore(2);
        s.acquire();
        if not s.try_acquire() { return 38; }
        if s.try_acquire() { return 39; }
        s.release();
        if not s.try_acquire() { return 40; }
        s.release();
        s.release();
        bool caught = false;
        try {
            Semaphore bad = Semaphore(-1);
        } catch (InvalidOperationException error) {
            caught = true;
        }
        if not caught { return 41; }
    }

    return 0;
}
