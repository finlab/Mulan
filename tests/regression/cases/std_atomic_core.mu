unit std_atomic_core;

use std.atomic;

unsafe Atomic<int> g_counter = Atomic<int>(0);
unsafe Atomic<int> g_lock = Atomic<int>(0);

int counter_value() {
    // SAFETY: the unit-level atomic is only accessed through its atomic API.
    unsafe { return g_counter.load(MemoryOrder.Relaxed); }
}

void lock_acquire() {
    int expected = 0;
    while true {
        // SAFETY: the unit-level atomic is only accessed through its atomic API.
        unsafe {
            if g_lock.compare_exchange(expected, 1, MemoryOrder.Acquire, MemoryOrder.Relaxed) {
                return;
            }
        }
        expected = 0;
    }
}

void lock_release() {
    // SAFETY: the unit-level atomic is only accessed through its atomic API.
    unsafe { g_lock.store(0, MemoryOrder.Release); }
}

struct Holder {
    Atomic<int> cell;
}

int main() {
    Atomic<int> a = Atomic<int>(0);
    if a.load(MemoryOrder.Relaxed) != 0 { return 1; }
    a.store(5, MemoryOrder.Release);
    if a.load(MemoryOrder.Acquire) != 5 { return 2; }
    if a.fetch_add(3, MemoryOrder.Relaxed) != 5 { return 3; }
    if a.load(MemoryOrder.SeqCst) != 8 { return 4; }
    if a.swap(11, MemoryOrder.AcqRel) != 8 { return 5; }
    int expected = 11;
    if not a.compare_exchange(expected, 20, MemoryOrder.AcqRel, MemoryOrder.Acquire) {
        return 6;
    }
    if a.load(MemoryOrder.Relaxed) != 20 { return 7; }
    expected = 99;
    if a.compare_exchange(expected, 30, MemoryOrder.Relaxed, MemoryOrder.Relaxed) {
        return 8;
    }
    if expected != 20 { return 9; }
    if a.fetch_sub(2, MemoryOrder.Relaxed) != 20 { return 10; }
    if a.fetch_or(1, MemoryOrder.Relaxed) != 18 { return 11; }
    if a.fetch_and(22, MemoryOrder.Relaxed) != 19 { return 12; }
    if a.fetch_xor(3, MemoryOrder.Relaxed) != 18 { return 13; }
    if a.load(MemoryOrder.Relaxed) != 17 { return 14; }
    if sizeof(Atomic<int>) != 4 or alignof(Atomic<int>) != 4 { return 15; }
    if sizeof(Atomic<long>) != 8 or alignof(Atomic<long>) != 8 { return 16; }

    Atomic<bool> flag = Atomic<bool>(false);
    bool expected_flag = false;
    if not flag.compare_exchange(expected_flag, true, MemoryOrder.AcqRel,
                                 MemoryOrder.Acquire) {
        return 17;
    }
    if not flag.load(MemoryOrder.Acquire) { return 18; }
    if flag.swap(false, MemoryOrder.AcqRel) != true { return 19; }
    if flag.load(MemoryOrder.Relaxed) { return 20; }

    int slot = 42;
    int* pointer = &slot;
    Atomic<int*> ptr = Atomic<int*>(null);
    ptr.store(pointer, MemoryOrder.Release);
    if ptr.load(MemoryOrder.Acquire) != pointer { return 21; }
    int* expected_pointer = pointer;
    if not ptr.compare_exchange(expected_pointer, null, MemoryOrder.AcqRel,
                                MemoryOrder.Acquire) {
        return 22;
    }
    if ptr.load(MemoryOrder.Relaxed) != null { return 23; }

    // Move only: move construction/assignment and struct field.
    Atomic<int> source = Atomic<int>(5);
    Atomic<int> moved = move source;
    if moved.load(MemoryOrder.Relaxed) != 5 { return 24; }
    Atomic<int> target = Atomic<int>(7);
    target = move moved;
    if target.load(MemoryOrder.Relaxed) != 5 { return 25; }
    Holder h = { Atomic<int>(9) };
    if h.cell.load(MemoryOrder.Relaxed) != 9 { return 26; }

    // Primitive calls in unsafe code (explicit and inferred type arguments).
    int raw = 5;
    // SAFETY: raw is a naturally aligned 32-bit slot used only through atomics here.
    unsafe {
        int old = atomic_load<int>(&raw, MemoryOrder.Acquire);
        atomic_store<int>(&raw, old + 1, MemoryOrder.Release);
        int seen = 6;
        if not atomic_compare_exchange<int>(&raw, seen, 9, MemoryOrder.AcqRel,
                                            MemoryOrder.Acquire) {
            return 27;
        }
        if atomic_fetch_add<int>(&raw, 1, MemoryOrder.Relaxed) != 9 { return 28; }
        if atomic_fetch_add(&raw, 1, MemoryOrder.Relaxed) != 10 { return 29; }
        int weak_expected = 11;
        while not atomic_compare_exchange_weak<int>(&raw, weak_expected, 12,
                                                    MemoryOrder.AcqRel, MemoryOrder.Acquire) {
            weak_expected = 11;
        }
        if atomic_swap<int>(&raw, 13, MemoryOrder.AcqRel) != 12 { return 30; }
        // SAFETY: no address precondition; fence order is a valid constant.
        atomic_fence(MemoryOrder.SeqCst);
        spin_hint();
    }
    if raw != 13 { return 31; }

    // Cross-task atomics: four para sections increment a shared unsafe atomic.
    // SAFETY: shared unit-level atomic accessed only through atomic operations.
    para {
        {
            int i = 0;
            while i < 5000 {
                // SAFETY: shared unit-level atomic access.
                unsafe { g_counter.fetch_add(1, MemoryOrder.Relaxed); }
                i += 1;
            }
        }
        {
            int i = 0;
            while i < 5000 {
                // SAFETY: shared unit-level atomic access.
                unsafe { g_counter.fetch_add(1, MemoryOrder.Relaxed); }
                i += 1;
            }
        }
        {
            int i = 0;
            while i < 5000 {
                // SAFETY: shared unit-level atomic access.
                unsafe { g_counter.fetch_add(1, MemoryOrder.Relaxed); }
                i += 1;
            }
        }
        {
            int i = 0;
            while i < 5000 {
                // SAFETY: shared unit-level atomic access.
                unsafe { g_counter.fetch_add(1, MemoryOrder.Relaxed); }
                i += 1;
            }
        }
    }
    if counter_value() != 20000 { return 32; }

    // CAS spin lock across two tasks.
    para {
        {
            int i = 0;
            while i < 2000 {
                lock_acquire();
                lock_release();
                i += 1;
            }
        }
        {
            int i = 0;
            while i < 2000 {
                lock_acquire();
                lock_release();
                i += 1;
            }
        }
    }
    return 0;
}
