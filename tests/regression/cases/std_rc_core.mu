unit std_rc_core;

use std.rc;
use std.atomic;

int main() {
    // Arc / WeakArc: counting, copy/move, downgrade/upgrade.
    {
        Arc<int> a = Arc<int>(5);
        if a.value() != 5 { return 1; }
        if a.strong_count() != 1 or a.weak_count() != 0 { return 2; }
        Arc<int> b = a;
        if a.strong_count() != 2 { return 3; }
        WeakArc<int> w = a.downgrade();
        if a.weak_count() != 1 or b.weak_count() != 1 { return 4; }
        if w.strong_count() != 2 or w.weak_count() != 1 { return 5; }
        {
            Option<Arc<int>> up = w.upgrade();
            if up.is_none() { return 6; }
            Arc<int> c = (move up).unwrap();
            if c.value() != 5 or a.strong_count() != 3 { return 7; }
        }
        if a.strong_count() != 2 { return 8; }
        a = Arc<int>(9);
        if a.value() != 9 or b.value() != 5 or b.strong_count() != 1 { return 9; }
        if w.strong_count() != 1 { return 10; }
        b = move a;
        if b.value() != 9 or b.strong_count() != 1 { return 11; }
        b = Arc<int>(11);
        if w.strong_count() != 0 { return 12; }
        Option<Arc<int>> none = w.upgrade();
        if none.is_some() { return 13; }
        if w.weak_count() != 1 or w.strong_count() != 0 { return 14; }
    }

    // WeakArc upgrade must not resurrect after the last strong handle drops inside a scope.
    {
        Arc<int> keep = Arc<int>(0);
        WeakArc<int> stale = keep.downgrade();
        {
            Arc<int> a = Arc<int>(3);
            stale = a.downgrade();
            if stale.upgrade().is_none() { return 15; }
        }
        if stale.strong_count() != 0 { return 16; }
        if stale.upgrade().is_some() { return 17; }
        if stale.weak_count() != 1 { return 39; }
    }

    // Arc<Atomic<T>> shared across tasks: handle copies cross the task boundary, and the
    // captured copies are released when the tasks finish.
    {
        Arc<Atomic<int>> counter = Arc<Atomic<int>>(Atomic<int>(0));
        int[2] results = para {
            {
                int i = 0;
                while i < 2000 {
                    counter.value().fetch_add(1, MemoryOrder.Relaxed);
                    i += 1;
                }
                counter.value().load(MemoryOrder.Acquire)
            }
            {
                int i = 0;
                while i < 2000 {
                    counter.value().fetch_add(1, MemoryOrder.Relaxed);
                    i += 1;
                }
                counter.value().load(MemoryOrder.Acquire)
            }
        };
        if counter.value().load(MemoryOrder.Acquire) != 4000 { return 18; }
        if counter.strong_count() != 1 { return 19; }
        if results[0] < 1 or results[1] < 1 { return 20; }
    }

    // Arc<Arc<int>> nested handle copies.
    {
        Arc<Arc<int>> outer = Arc<Arc<int>>(Arc<int>(21));
        Arc<Arc<int>> outer2 = outer;
        if outer2.value().value() != 21 { return 21; }
        if outer2.strong_count() != 2 { return 22; }
        if outer2.value().strong_count() != 1 { return 23; }
    }

    // Rc / Weak: single-thread non-atomic counters.
    {
        Rc<int> r = Rc<int>(7);
        if r.value() != 7 or r.strong_count() != 1 or r.weak_count() != 0 { return 30; }
        Weak<int> rw = r.downgrade();
        Rc<int> r2 = r;
        if r.strong_count() != 2 or r.weak_count() != 1 { return 31; }
        Option<Rc<int>> ru = rw.upgrade();
        if ru.is_none() { return 32; }
        Rc<int> r3 = (move ru).unwrap();
        if r3.value() != 7 or r.strong_count() != 3 { return 33; }
        r3 = Rc<int>(8);
        if r.strong_count() != 2 or r3.value() != 8 { return 34; }
        r2 = move r;
        if r2.value() != 7 or r2.strong_count() != 1 { return 35; }
        r2 = Rc<int>(9);
        if rw.strong_count() != 0 or rw.upgrade().is_some() { return 36; }
        if rw.weak_count() != 1 { return 37; }
        Weak<int> rw2 = rw;
        if rw2.weak_count() != 2 { return 38; }
    }

    return 0;
}
