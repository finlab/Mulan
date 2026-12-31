// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.atomic;
use std.time;

// std.sync — blocking synchronization primitives (sync-api §4, 16 S16.1.R05).
//
// State words use std.atomic primitives; blocking uses the runtime address wait/wake
// hooks (`muc_rt_wait32`/`muc_rt_wake32`, runtime-abi §8.3): a task parks, a plain OS
// thread blocks. wait/wake are hints only; callers order the state words with
// release/acquire. Mutex/RwLock/SpinLock are non-recursive and not poisoning; lock
// words are 4-byte aligned fields.

extern int muc_rt_wait32(void* address, uint expected, long timeout_ns);
extern void muc_rt_wake32(void* address, int count);
// Preemption-disable depth shared with the task runtime: a saved lock depth keeps a task
// from being preempted at a safepoint while it holds a spin lock (deadlock avoidance).
extern void muc_task_lock_enter();
extern void muc_task_lock_leave();

private const uint __RW_WRITER = 0x80000000u;
private const uint __RW_READERS = 0x7FFFFFFFu;

internal void __sync_wait(uint* address, uint expected) {
    // SAFETY: address is a naturally aligned 32-bit state word owned by the primitive.
    unsafe {
        const int status = muc_rt_wait32(address as void*, expected, -1L);
        if status != 0 { throw InvalidOperationException(); }
    }
}

internal void __sync_wake(uint* address, int count) {
    // SAFETY: address is a naturally aligned 32-bit state word owned by the primitive.
    unsafe { muc_rt_wake32(address as void*, count); }
}

internal void __mutex_acquire(uint* state) {
    while true {
        uint expected = 0u;
        bool acquired = false;
        // SAFETY: state points to a live naturally aligned lock word.
        unsafe {
            acquired = atomic_compare_exchange<uint>(state, expected, 1u,
                                                      MemoryOrder.Acquire,
                                                      MemoryOrder.Relaxed);
        }
        if acquired { return; }
        if expected != 0u { __sync_wait(state, expected); }
    }
}

internal void __mutex_release(uint* state) {
    // SAFETY: state points to a lock word held by the releasing guard.
    unsafe { atomic_store<uint>(state, 0u, MemoryOrder.Release); }
    __sync_wake(state, 1);
}

// ---------------------------------------------------------------------------
// SpinLock<T>

public nocopy struct SpinLock<T> where T: sendable(T) & movable(T) {
private:
    uint locked;
    T payload;

public:
    public SpinLock(T initial) {
        locked = 0u;
        payload = move initial;
    }

    public SpinLockGuard<T> lock() const {
        uint* state_ptr = null;
        T* value_ptr = null;
        // SAFETY: state and payload live as long as the SpinLock root.
        unsafe {
            state_ptr = (&locked) as uint*;
            value_ptr = (&payload) as T*;
        }
        while true {
            uint expected = 0u;
            bool acquired = false;
            // SAFETY: state_ptr points to the live locked word.
            unsafe {
                acquired = atomic_compare_exchange<uint>(state_ptr, expected, 1u,
                                                          MemoryOrder.Acquire,
                                                          MemoryOrder.Relaxed);
            }
            if acquired {
                // SAFETY: acquired the spin lock; mark this section preemption-disabled.
                unsafe { muc_task_lock_enter(); }
                // SAFETY: the guard takes ownership of the acquired lock.
                unsafe { return SpinLockGuard<T>.__from_raw(state_ptr, value_ptr); }
            }
            spin_hint();
        }
        // Unreachable.
        // SAFETY: keeps the type checker satisfied on all paths.
        unsafe { throw InvalidOperationException(); }
    }

    public Option<SpinLockGuard<T>> try_lock() const {
        uint* state_ptr = null;
        T* value_ptr = null;
        // SAFETY: state and payload live as long as the SpinLock root.
        unsafe {
            state_ptr = (&locked) as uint*;
            value_ptr = (&payload) as T*;
        }
        uint expected = 0u;
        bool acquired = false;
        // SAFETY: state_ptr points to the live locked word.
        unsafe {
            acquired = atomic_compare_exchange<uint>(state_ptr, expected, 1u,
                                                      MemoryOrder.Acquire,
                                                      MemoryOrder.Relaxed);
        }
        if not acquired { return None; }
        // SAFETY: acquired the spin lock; mark this section preemption-disabled.
        unsafe { muc_task_lock_enter(); }
        // SAFETY: the guard takes ownership of the acquired lock.
        unsafe { return Some(SpinLockGuard<T>.__from_raw(state_ptr, value_ptr)); }
    }

    public R with<R>(delegate (ref T) => R body) const {
        SpinLockGuard<T> guard = lock();
        ref T slot = guard.value();
        return body(slot);
    }
}

public nocopy struct SpinLockGuard<T> where T: sendable(T) & movable(T) {
private:
    uint* state_ptr;
    T* value_ptr;

    private SpinLockGuard(uint* state, T* value) {
        state_ptr = state;
        value_ptr = value;
    }

    private void __release() {
        uint* state = state_ptr;
        state_ptr = null;
        value_ptr = null;
        if state != null {
            // SAFETY: state points to the SpinLock word owned by this guard.
            unsafe { atomic_store<uint>(state, 0u, MemoryOrder.Release); }
            // SAFETY: releases the preemption-disable depth taken by lock()/try_lock().
            unsafe { muc_task_lock_leave(); }
        }
    }

public:
    /// # Safety
    /// `state` and `value` must remain valid for the guard's lifetime; the caller owns
    /// the acquired spin lock.
    public static unsafe SpinLockGuard<T> __from_raw(uint* state, T* value) {
        // SAFETY: the caller transfers one acquired spin lock to the guard.
        unsafe { return SpinLockGuard<T>(state, value); }
    }

    public SpinLockGuard(move SpinLockGuard<T> other) {
        state_ptr = other.state_ptr;
        value_ptr = other.value_ptr;
        other.state_ptr = null;
        other.value_ptr = null;
    }

    public void operator=(move SpinLockGuard<T> other) {
        if (&other == this) { return; }
        __release();
        state_ptr = other.state_ptr;
        value_ptr = other.value_ptr;
        other.state_ptr = null;
        other.value_ptr = null;
    }

    public ~SpinLockGuard() {
        __release();
    }

    public ref T value() {
        // SAFETY: value_ptr points to the payload protected by this guard.
        unsafe { return *value_ptr; }
    }
}

// ---------------------------------------------------------------------------
// Mutex<T>

public nocopy struct Mutex<T> where T: sendable(T) & movable(T) {
private:
    uint state;
    T payload;

public:
    public Mutex(T initial) {
        state = 0u;
        payload = move initial;
    }

    public MutexGuard<T> lock() const {
        uint* state_ptr = null;
        T* value_ptr = null;
        // SAFETY: state and payload live as long as the Mutex root.
        unsafe {
            state_ptr = (&state) as uint*;
            value_ptr = (&payload) as T*;
        }
        __mutex_acquire(state_ptr);
        // SAFETY: the guard takes ownership of the acquired mutex.
        unsafe { return MutexGuard<T>.__from_raw(state_ptr, value_ptr); }
    }

    public Option<MutexGuard<T>> try_lock() const {
        uint* state_ptr = null;
        T* value_ptr = null;
        // SAFETY: state and payload live as long as the Mutex root.
        unsafe {
            state_ptr = (&state) as uint*;
            value_ptr = (&payload) as T*;
        }
        uint expected = 0u;
        bool acquired = false;
        // SAFETY: state_ptr points to the live mutex word.
        unsafe {
            acquired = atomic_compare_exchange<uint>(state_ptr, expected, 1u,
                                                      MemoryOrder.Acquire,
                                                      MemoryOrder.Relaxed);
        }
        if not acquired { return None; }
        // SAFETY: the guard takes ownership of the acquired mutex.
        unsafe { return Some(MutexGuard<T>.__from_raw(state_ptr, value_ptr)); }
    }

    public R with<R>(delegate (ref T) => R body) const {
        MutexGuard<T> guard = lock();
        ref T slot = guard.value();
        return body(slot);
    }
}

public nocopy struct MutexGuard<T> where T: sendable(T) & movable(T) {
private:
    uint* state_ptr;
    T* value_ptr;

    private MutexGuard(uint* state, T* value) {
        state_ptr = state;
        value_ptr = value;
    }

    private void __release() {
        uint* state = state_ptr;
        state_ptr = null;
        value_ptr = null;
        if state != null { __mutex_release(state); }
    }

public:
    /// # Safety
    /// `state` and `value` must remain valid for the guard's lifetime; the caller owns
    /// the acquired mutex.
    public static unsafe MutexGuard<T> __from_raw(uint* state, T* value) {
        // SAFETY: the caller transfers one acquired mutex to the guard.
        unsafe { return MutexGuard<T>(state, value); }
    }

    public MutexGuard(move MutexGuard<T> other) {
        state_ptr = other.state_ptr;
        value_ptr = other.value_ptr;
        other.state_ptr = null;
        other.value_ptr = null;
    }

    public void operator=(move MutexGuard<T> other) {
        if (&other == this) { return; }
        __release();
        state_ptr = other.state_ptr;
        value_ptr = other.value_ptr;
        other.state_ptr = null;
        other.value_ptr = null;
    }

    public ~MutexGuard() {
        __release();
    }

    public ref T value() {
        // SAFETY: value_ptr points to the payload protected by this guard.
        unsafe { return *value_ptr; }
    }

    // Internal bridge used by Condvar::wait (the guard must be root-bound by the caller).
    public uint* __state_pointer() const { return state_ptr; }
    public void __restore_ownership(uint* state, T* value) {
        state_ptr = state;
        value_ptr = value;
    }
    public T* __value_pointer() const { return value_ptr; }
    public void __suspend_ownership() {
        state_ptr = null;
        value_ptr = null;
    }
}

// ---------------------------------------------------------------------------
// RwLock<T>

public nocopy struct RwLock<T> where T: sendable(T) & shareable(T) & movable(T) {
private:
    uint state;
    uint writers_waiting;
    T payload;

    private void __pointers(uint** state_out, uint** waiting_out, T** value_out) const {
        // SAFETY: the fields live as long as the RwLock root.
        unsafe {
            *state_out = (&state) as uint*;
            *waiting_out = (&writers_waiting) as uint*;
            *value_out = (&payload) as T*;
        }
    }

public:
    public RwLock(T initial) {
        state = 0u;
        writers_waiting = 0u;
        payload = move initial;
    }

    public RwLockReadGuard<T> read() const {
        uint* state_ptr = null;
        uint* waiting_ptr = null;
        T* value_ptr = null;
        __pointers(&state_ptr, &waiting_ptr, &value_ptr);
        while true {
            uint waiting = 0u;
            // SAFETY: waiting_ptr points to the live writers_waiting word.
            unsafe { waiting = atomic_load<uint>(waiting_ptr, MemoryOrder.Acquire); }
            if waiting != 0u {
                __sync_wait(waiting_ptr, waiting);
                continue;
            }
            uint observed = 0u;
            // SAFETY: state_ptr points to the live rwlock word.
            unsafe { observed = atomic_load<uint>(state_ptr, MemoryOrder.Relaxed); }
            if (observed & __RW_WRITER) != 0u {
                __sync_wait(state_ptr, observed);
                continue;
            }
            if (observed & __RW_READERS) == __RW_READERS {
                throw InvalidOperationException();
            }
            uint expected = observed;
            bool acquired = false;
            // SAFETY: CAS increments the reader count only when no writer bit is set.
            unsafe {
                acquired = atomic_compare_exchange<uint>(state_ptr, expected,
                                                          observed + 1u,
                                                          MemoryOrder.Acquire,
                                                          MemoryOrder.Relaxed);
            }
            if acquired {
                // SAFETY: the guard takes ownership of one reader hold.
                unsafe { return RwLockReadGuard<T>.__from_raw(state_ptr, value_ptr); }
            }
        }
        // SAFETY: unreachable.
        unsafe { throw InvalidOperationException(); }
    }

    public Option<RwLockReadGuard<T>> try_read() const {
        uint* state_ptr = null;
        uint* waiting_ptr = null;
        T* value_ptr = null;
        __pointers(&state_ptr, &waiting_ptr, &value_ptr);
        uint waiting = 0u;
        // SAFETY: waiting_ptr points to the live writers_waiting word.
        unsafe { waiting = atomic_load<uint>(waiting_ptr, MemoryOrder.Acquire); }
        if waiting != 0u { return None; }
        uint observed = 0u;
        // SAFETY: state_ptr points to the live rwlock word.
        unsafe { observed = atomic_load<uint>(state_ptr, MemoryOrder.Relaxed); }
        if (observed & __RW_WRITER) != 0u { return None; }
        if (observed & __RW_READERS) == __RW_READERS { return None; }
        uint expected = observed;
        bool acquired = false;
        // SAFETY: CAS increments the reader count only when no writer bit is set.
        unsafe {
            acquired = atomic_compare_exchange<uint>(state_ptr, expected, observed + 1u,
                                                      MemoryOrder.Acquire,
                                                      MemoryOrder.Relaxed);
        }
        if not acquired { return None; }
        // SAFETY: the guard takes ownership of one reader hold.
        unsafe { return Some(RwLockReadGuard<T>.__from_raw(state_ptr, value_ptr)); }
    }

    public RwLockWriteGuard<T> write() const {
        uint* state_ptr = null;
        uint* waiting_ptr = null;
        T* value_ptr = null;
        __pointers(&state_ptr, &waiting_ptr, &value_ptr);
        // SAFETY: waiting_ptr points to the live writers_waiting word.
        unsafe { atomic_fetch_add<uint>(waiting_ptr, 1u, MemoryOrder.Relaxed); }
        // A cancelled wait throws out of the loop; unwind the shared-state changes made so
        // far (an installed writer bit and this writer's waiting marker) before propagating.
        bool installed_writer = false;
        try {
            while true {
                uint observed = 0u;
                // SAFETY: state_ptr points to the live rwlock word.
                unsafe { observed = atomic_load<uint>(state_ptr, MemoryOrder.Relaxed); }
                if (observed & __RW_WRITER) == 0u {
                    uint expected = observed;
                    bool flagged = false;
                    // SAFETY: install the writer bit with a CAS on the live state word.
                    unsafe {
                        flagged = atomic_compare_exchange<uint>(state_ptr, expected,
                                                                 observed | __RW_WRITER,
                                                                 MemoryOrder.Acquire,
                                                                 MemoryOrder.Relaxed);
                    }
                    if flagged {
                        installed_writer = true;
                        // Wait for all current readers to drain.
                        while true {
                            uint current = 0u;
                            // SAFETY: state_ptr points to the live rwlock word.
                            unsafe {
                                current = atomic_load<uint>(state_ptr,
                                                            MemoryOrder.Acquire);
                            }
                            if (current & __RW_READERS) == 0u { break; }
                            __sync_wait(state_ptr, current);
                        }
                        // The writer bit now belongs to the returned guard, not to rollback.
                        installed_writer = false;
                        uint previous = 0u;
                        // SAFETY: drop this writer's waiting marker.
                        unsafe {
                            previous = atomic_fetch_sub<uint>(waiting_ptr, 1u,
                                                              MemoryOrder.Relaxed);
                        }
                        if previous == 1u { __sync_wake(waiting_ptr, -1); }
                        // SAFETY: the guard owns the exclusive writer hold.
                        unsafe {
                            return RwLockWriteGuard<T>.__from_raw(state_ptr, value_ptr);
                        }
                    }
                    observed = expected;
                }
                if observed != 0u {
                    __sync_wait(state_ptr, observed);
                } else {
                    spin_hint();
                }
            }
        } catch (Exception error) {
            if installed_writer {
                // SAFETY: clear only the writer bit this call installed; reader holds stay.
                unsafe {
                    atomic_fetch_and<uint>(state_ptr, __RW_READERS, MemoryOrder.Release);
                }
                __sync_wake(state_ptr, -1);
            }
            uint remaining = 0u;
            // SAFETY: roll back this writer's waiting marker.
            unsafe {
                remaining = atomic_fetch_sub<uint>(waiting_ptr, 1u, MemoryOrder.Relaxed);
            }
            if remaining == 1u { __sync_wake(waiting_ptr, -1); }
            throw;
        }
        // SAFETY: unreachable.
        unsafe { throw InvalidOperationException(); }
    }

    public Option<RwLockWriteGuard<T>> try_write() const {
        uint* state_ptr = null;
        uint* waiting_ptr = null;
        T* value_ptr = null;
        __pointers(&state_ptr, &waiting_ptr, &value_ptr);
        uint waiting = 0u;
        // SAFETY: waiting_ptr points to the live writers_waiting word.
        unsafe { waiting = atomic_load<uint>(waiting_ptr, MemoryOrder.Acquire); }
        if waiting != 0u { return None; }
        uint expected = 0u;
        bool acquired = false;
        // SAFETY: CAS installs the writer bit only when the word is completely free.
        unsafe {
            acquired = atomic_compare_exchange<uint>(state_ptr, expected, __RW_WRITER,
                                                      MemoryOrder.Acquire,
                                                      MemoryOrder.Relaxed);
        }
        if not acquired { return None; }
        // SAFETY: the guard owns the exclusive writer hold.
        unsafe { return Some(RwLockWriteGuard<T>.__from_raw(state_ptr, value_ptr)); }
    }
}

public nocopy struct RwLockReadGuard<T> where T: sendable(T) & shareable(T) & movable(T) {
private:
    uint* state_ptr;
    T* value_ptr;

    private RwLockReadGuard(uint* state, T* value) {
        state_ptr = state;
        value_ptr = value;
    }

    private void __release() {
        uint* state = state_ptr;
        state_ptr = null;
        value_ptr = null;
        if state == null { return; }
        uint previous = 0u;
        // SAFETY: state points to the live rwlock word; drop one reader hold.
        unsafe {
            previous = atomic_fetch_sub<uint>(state, 1u, MemoryOrder.Release);
        }
        if (previous & __RW_READERS) == 1u {
            // The last reader may release a writer waiting on the state word.
            __sync_wake(state, -1);
        }
    }

public:
    /// # Safety
    /// `state` and `value` must remain valid for the guard's lifetime; the caller owns
    /// one reader hold.
    public static unsafe RwLockReadGuard<T> __from_raw(uint* state, T* value) {
        // SAFETY: the caller transfers one acquired reader hold to the guard.
        unsafe { return RwLockReadGuard<T>(state, value); }
    }

    public RwLockReadGuard(move RwLockReadGuard<T> other) {
        state_ptr = other.state_ptr;
        value_ptr = other.value_ptr;
        other.state_ptr = null;
        other.value_ptr = null;
    }

    public void operator=(move RwLockReadGuard<T> other) {
        if (&other == this) { return; }
        __release();
        state_ptr = other.state_ptr;
        value_ptr = other.value_ptr;
        other.state_ptr = null;
        other.value_ptr = null;
    }

    public ~RwLockReadGuard() {
        __release();
    }

    public const ref T value() const {
        // SAFETY: value_ptr points to the payload protected by this guard.
        unsafe { return *value_ptr; }
    }
}

public nocopy struct RwLockWriteGuard<T> where T: sendable(T) & shareable(T) & movable(T) {
private:
    uint* state_ptr;
    T* value_ptr;

    private RwLockWriteGuard(uint* state, T* value) {
        state_ptr = state;
        value_ptr = value;
    }

    private void __release() {
        uint* state = state_ptr;
        state_ptr = null;
        value_ptr = null;
        if state == null { return; }
        // SAFETY: release the exclusive writer hold; wake all readers and writers.
        unsafe { atomic_store<uint>(state, 0u, MemoryOrder.Release); }
        __sync_wake(state, -1);
    }

public:
    /// # Safety
    /// `state` and `value` must remain valid for the guard's lifetime; the caller owns
    /// the exclusive writer hold.
    public static unsafe RwLockWriteGuard<T> __from_raw(uint* state, T* value) {
        // SAFETY: the caller transfers the exclusive writer hold to the guard.
        unsafe { return RwLockWriteGuard<T>(state, value); }
    }

    public RwLockWriteGuard(move RwLockWriteGuard<T> other) {
        state_ptr = other.state_ptr;
        value_ptr = other.value_ptr;
        other.state_ptr = null;
        other.value_ptr = null;
    }

    public void operator=(move RwLockWriteGuard<T> other) {
        if (&other == this) { return; }
        __release();
        state_ptr = other.state_ptr;
        value_ptr = other.value_ptr;
        other.state_ptr = null;
        other.value_ptr = null;
    }

    public ~RwLockWriteGuard() {
        __release();
    }

    public ref T value() {
        // SAFETY: value_ptr points to the payload protected by this guard.
        unsafe { return *value_ptr; }
    }
}

// ---------------------------------------------------------------------------
// Condvar

public nocopy struct Condvar {
private:
    uint sequence;

    private uint* __sequence_pointer() const {
        // SAFETY: sequence is a live naturally aligned atomic word.
        unsafe { return (&sequence) as uint*; }
    }

public:
    public Condvar() {
        sequence = 0u;
    }

    public MutexGuard<T> wait<T>(ref MutexGuard<T> guard) const
        where T: sendable(T) & movable(T) {
        uint* state_ptr = guard.__state_pointer();
        T* value_ptr = guard.__value_pointer();
        uint* seq_ptr = __sequence_pointer();
        uint observed = 0u;
        // SAFETY: seq_ptr points to this condvar's live sequence word.
        unsafe { observed = atomic_load<uint>(seq_ptr, MemoryOrder.Acquire); }
        guard.__suspend_ownership();
        __mutex_release(state_ptr);
        try {
            while true {
                uint current = 0u;
                // SAFETY: seq_ptr points to this condvar's live sequence word.
                unsafe { current = atomic_load<uint>(seq_ptr, MemoryOrder.Acquire); }
                if current != observed { break; }
                __sync_wait(seq_ptr, observed);
            }
        } catch (Exception e) {
            __mutex_acquire(state_ptr);
            guard.__restore_ownership(state_ptr, value_ptr);
            throw;
        }
        __mutex_acquire(state_ptr);
        // SAFETY: the caller resumes holding the same mutex through the returned guard.
        unsafe { return MutexGuard<T>.__from_raw(state_ptr, value_ptr); }
    }

    public bool wait_timeout<T>(ref MutexGuard<T> guard, Duration timeout) const
        where T: sendable(T) & movable(T) {
        uint* state_ptr = guard.__state_pointer();
        T* value_ptr = guard.__value_pointer();
        uint* seq_ptr = __sequence_pointer();
        uint observed = 0u;
        // SAFETY: seq_ptr points to this condvar's live sequence word.
        unsafe { observed = atomic_load<uint>(seq_ptr, MemoryOrder.Acquire); }
        guard.__suspend_ownership();
        __mutex_release(state_ptr);
        const long timeout_ns = timeout.as_nanoseconds();
        const SteadyTime start = SteadyTime.now();
        bool signaled = false;
        try {
            // The loop always re-checks the wake sequence at least once (also for timeout <= 0,
            // which never parks): a notify that raced with the observed snapshot is not lost.
            while true {
                uint current = 0u;
                // SAFETY: seq_ptr points to this condvar's live sequence word.
                unsafe { current = atomic_load<uint>(seq_ptr, MemoryOrder.Acquire); }
                if current != observed { signaled = true; break; }
                const long elapsed = start.elapsed().as_nanoseconds();
                const long left = if timeout_ns <= elapsed { 0 } else { timeout_ns - elapsed };
                if left <= 0 { break; }
                // SAFETY: seq_ptr points to this condvar's live sequence word.
                unsafe {
                    const int status = muc_rt_wait32(seq_ptr as void*, observed, left);
                    // MUC_WAIT_TIMEOUT: this waiter timed out without being woken. Another
                    // waiter's notify_one changes the shared sequence, so a timeout must not
                    // be reinterpreted as a signal for this waiter.
                    if status == 1 { break; }
                    if status != 0 { throw InvalidOperationException(); }
                }
            }
        } catch (Exception e) {
            __mutex_acquire(state_ptr);
            guard.__restore_ownership(state_ptr, value_ptr);
            throw;
        }
        __mutex_acquire(state_ptr);
        guard.__restore_ownership(state_ptr, value_ptr);
        return signaled;
    }

    // Internal bridge for std.channel select: address of the wake sequence word bumped
    // by notify_one / notify_all.
    public uint* __wake_address() const {
        return __sequence_pointer();
    }

    public void notify_one() const {
        uint* seq_ptr = __sequence_pointer();
        // SAFETY: seq_ptr points to this condvar's live sequence word.
        unsafe { atomic_fetch_add<uint>(seq_ptr, 1u, MemoryOrder.Release); }
        __sync_wake(seq_ptr, 1);
    }

    public void notify_all() const {
        uint* seq_ptr = __sequence_pointer();
        // SAFETY: seq_ptr points to this condvar's live sequence word.
        unsafe { atomic_fetch_add<uint>(seq_ptr, 1u, MemoryOrder.Release); }
        __sync_wake(seq_ptr, -1);
    }
}

// ---------------------------------------------------------------------------
// Once

public nocopy struct Once {
private:
    uint state;  // 0 = uninitialized, 1 = running, 2 = done

    private uint* __state_pointer() const {
        // SAFETY: state is a live naturally aligned atomic word.
        unsafe { return (&state) as uint*; }
    }

    private void __reset_after_failure(uint* state_ptr) const {
        // SAFETY: state_ptr points to this Once's live state word.
        unsafe { atomic_store<uint>(state_ptr, 0u, MemoryOrder.Release); }
        __sync_wake(state_ptr, -1);
    }

public:
    public Once() {
        state = 0u;
    }

    public bool is_done() const {
        uint* state_ptr = __state_pointer();
        uint current = 0u;
        // SAFETY: state_ptr points to this Once's live state word.
        unsafe { current = atomic_load<uint>(state_ptr, MemoryOrder.Acquire); }
        return current == 2u;
    }

    public void call_once(delegate () => void body) const {
        uint* state_ptr = __state_pointer();
        while true {
            uint current = 0u;
            // SAFETY: state_ptr points to this Once's live state word.
            unsafe { current = atomic_load<uint>(state_ptr, MemoryOrder.Acquire); }
            if current == 2u { return; }
            if current == 0u {
                uint expected = 0u;
                bool owner = false;
                // SAFETY: CAS claims the single runner role.
                unsafe {
                    owner = atomic_compare_exchange<uint>(state_ptr, expected, 1u,
                                                           MemoryOrder.AcqRel,
                                                           MemoryOrder.Acquire);
                }
                if owner {
                    try {
                        body();
                    } catch (Exception error) {
                        __reset_after_failure(state_ptr);
                        throw;
                    }
                    // SAFETY: publish completion and wake all waiters.
                    unsafe {
                        atomic_store<uint>(state_ptr, 2u, MemoryOrder.Release);
                    }
                    __sync_wake(state_ptr, -1);
                    return;
                }
            }
            __sync_wait(state_ptr, 1u);
        }
    }
}

// ---------------------------------------------------------------------------
// Barrier

internal struct BarrierState {
public:
    public uint arrived;
    public uint parties;

    public BarrierState(uint arrived_arg, uint parties_arg) {
        arrived = arrived_arg;
        parties = parties_arg;
    }
}

public nocopy struct Barrier {
private:
    Mutex<BarrierState> __state;
    uint __generation;

    private uint* __generation_pointer() const {
        // SAFETY: __generation is a live naturally aligned atomic word.
        unsafe { return (&__generation) as uint*; }
    }

public:
    public Barrier(isize parties) {
        if parties < 1 or parties > 0x7FFFFFFF {
            throw InvalidOperationException();
        }
        __state = Mutex<BarrierState>(BarrierState(0u, parties as uint));
        __generation = 0u;
    }

    public void wait() const {
        uint* generation_ptr = __generation_pointer();
        uint my_generation = 0u;
        bool last = false;
        {
            MutexGuard<BarrierState> guard = __state.lock();
            ref BarrierState current_state = guard.value();
            // SAFETY: generation_ptr points to the live generation word.
            unsafe {
                my_generation = atomic_load<uint>(generation_ptr, MemoryOrder.Acquire);
            }
            current_state.arrived += 1u;
            if current_state.arrived == current_state.parties {
                current_state.arrived = 0u;
                // SAFETY: generation_ptr points to the live generation word.
                unsafe {
                    atomic_store<uint>(generation_ptr, my_generation + 1u,
                                       MemoryOrder.Release);
                }
                last = true;
            }
        }
        if last {
            __sync_wake(generation_ptr, -1);
            return;
        }
        try {
            while true {
                uint current = 0u;
                // SAFETY: generation_ptr points to the live generation word.
                unsafe { current = atomic_load<uint>(generation_ptr, MemoryOrder.Acquire); }
                if current != my_generation { return; }
                __sync_wait(generation_ptr, my_generation);
            }
        } catch (InvalidOperationException error) {
            // Cancelled while waiting: withdraw this arrival unless the last participant
            // already advanced the generation (in which case the barrier released us).
            // Use non-blocking try_lock so a cancelled task cannot block on the mutex.
            while true {
                Option<MutexGuard<BarrierState>> locked = __state.try_lock();
                match move locked {
                    Some(guard): {
                        uint current = 0u;
                        // SAFETY: generation_ptr points to the live generation word.
                        unsafe {
                            current = atomic_load<uint>(generation_ptr, MemoryOrder.Acquire);
                        }
                        if current != my_generation { return; }
                        ref BarrierState current_state = guard.value();
                        if current_state.arrived > 0u {
                            current_state.arrived -= 1u;
                        }
                        throw;
                    }
                    None: { spin_hint(); }
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Semaphore

public nocopy struct Semaphore {
private:
    uint count;

    private uint* __count_pointer() const {
        // SAFETY: count is a live naturally aligned atomic word.
        unsafe { return (&count) as uint*; }
    }

public:
    public Semaphore(isize count) {
        if count < 0 or count > 0x7FFFFFFF {
            throw InvalidOperationException();
        }
        this.count = count as uint;
    }

    public void acquire() const {
        uint* count_ptr = __count_pointer();
        while true {
            uint observed = 0u;
            // SAFETY: count_ptr points to the live semaphore count word.
            unsafe { observed = atomic_load<uint>(count_ptr, MemoryOrder.Acquire); }
            if observed == 0u {
                __sync_wait(count_ptr, 0u);
                continue;
            }
            uint expected = observed;
            bool acquired = false;
            // SAFETY: CAS decrements the count only when it is nonzero.
            unsafe {
                acquired = atomic_compare_exchange<uint>(count_ptr, expected,
                                                          observed - 1u,
                                                          MemoryOrder.Acquire,
                                                          MemoryOrder.Relaxed);
            }
            if acquired { return; }
        }
    }

    public bool try_acquire() const {
        uint* count_ptr = __count_pointer();
        while true {
            uint observed = 0u;
            // SAFETY: count_ptr points to the live semaphore count word.
            unsafe { observed = atomic_load<uint>(count_ptr, MemoryOrder.Acquire); }
            if observed == 0u { return false; }
            uint expected = observed;
            bool acquired = false;
            // SAFETY: CAS decrements the count only when it is nonzero.
            unsafe {
                acquired = atomic_compare_exchange<uint>(count_ptr, expected,
                                                          observed - 1u,
                                                          MemoryOrder.Acquire,
                                                          MemoryOrder.Relaxed);
            }
            if acquired { return true; }
        }
        return false;
    }

    public void release() const {
        uint* count_ptr = __count_pointer();
        while true {
            uint observed = 0u;
            // SAFETY: count_ptr points to the live semaphore count word.
            unsafe { observed = atomic_load<uint>(count_ptr, MemoryOrder.Relaxed); }
            if observed == 0x7FFFFFFFu { throw ArithmeticException(); }
            uint expected = observed;
            bool released = false;
            // SAFETY: CAS increments the count when it does not overflow.
            unsafe {
                released = atomic_compare_exchange<uint>(count_ptr, expected,
                                                          observed + 1u,
                                                          MemoryOrder.Release,
                                                          MemoryOrder.Relaxed);
            }
            if released {
                __sync_wake(count_ptr, 1);
                return;
            }
        }
    }
}
