// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.mem;
use std.atomic;

extern void muc_rt_rc_overflow();

// Reference-count overflow is not recoverable: terminate instead of wrapping the 32-bit
// counter (13 S13.2.R00.2, S13.2.R04.8). The compiler runtime prints a diagnostic and
// aborts the process.
private void __rc_overflow() {
    // SAFETY: compiler-emitted runtime hook; does not return.
    unsafe { muc_rt_rc_overflow(); }
}

// std.rc — reference-counted ownership types (13 S13.2, sync-api §3).
//
// `Arc<T>` / `WeakArc<T>` use atomic counters and may cross task/thread boundaries when
// `T: sendable & shareable` (declared capabilities in 16 S16.1.R08.4). `Rc<T>` / `Weak<T>`
// use plain counters and stay single-thread.
//
// Control block counters: `strong` counts owning handles; `weak` counts Weak handles plus
// one token held while any strong handle exists. The last strong handle destroys the value
// and releases the token; whoever drops `weak` to zero frees the control block, so strong
// and weak handles dropping concurrently cannot both free it.

internal struct ArcInner<T> {
    public uint strong;
    public uint weak_refs;
    public T value;
}

internal struct RcInner<T> {
    public uint strong;
    public uint weak_refs;
    public T value;
}

public struct Arc<T> where T: sendable(T) & shareable(T) & movable(T) {
private:
    ArcInner<T>* inner;

    private Arc(ArcInner<T>* existing) {
        inner = existing;
    }

    private void __retain(ArcInner<T>* raw) {
        if raw == null { return; }
        // SAFETY: raw points to a live control block; increment its strong count.
        unsafe {
            const uint previous =
                atomic_fetch_add<uint>(&raw->strong, 1u, MemoryOrder.Relaxed);
            if previous == 0xFFFFFFFFu { __rc_overflow(); }
        }
    }

    private void __drop_strong(ArcInner<T>* raw) {
        if raw == null { return; }
        // SAFETY: raw points to a live control block with a strong reference held.
        unsafe {
            const uint previous =
                atomic_fetch_sub<uint>(&raw->strong, 1u, MemoryOrder.AcqRel);
            if previous == 1u {
                destroy_at<T>(&raw->value);
                const uint weak_previous =
                    atomic_fetch_sub<uint>(&raw->weak_refs, 1u, MemoryOrder.AcqRel);
                if weak_previous == 1u {
                    free_object<ArcInner<T>>(raw);
                }
            }
        }
    }

public:
    public Arc(T value) {
        ArcInner<T>* storage = null;
        // SAFETY: alloc_object returns uninitialized storage aligned for ArcInner<T>.
        unsafe { storage = alloc_object<ArcInner<T>>(); }
        if storage == null { throw OutOfMemoryException(); }
        // SAFETY: initialize the control block fields and construct the value in place.
        unsafe {
            storage->strong = 1u;
            storage->weak_refs = 1u;
        }
        // SAFETY: the value field is uninitialized raw storage owned by this block.
        unsafe {
            try {
                construct_at<T>(&storage->value, move value);
            } catch (Exception error) {
                free_object<ArcInner<T>>(storage);
                throw;
            }
        }
        inner = storage;
    }

    public Arc(const ref Arc<T> other) {
        inner = other.inner;
        __retain(inner);
    }

    public Arc(move Arc<T> other) {
        inner = other.inner;
        other.inner = null;
    }

    public void operator=(const ref Arc<T> other) {
        if (&other == this) { return; }
        ArcInner<T>* next = other.inner;
        __retain(next);
        ArcInner<T>* previous = inner;
        inner = next;
        __drop_strong(previous);
    }

    public void operator=(move Arc<T> other) {
        if (&other == this) { return; }
        ArcInner<T>* previous = inner;
        inner = other.inner;
        other.inner = null;
        __drop_strong(previous);
    }

    public ~Arc() {
        ArcInner<T>* current = inner;
        inner = null;
        __drop_strong(current);
    }

    /// # Safety
    /// aw\ must be a live arc control block owned by the caller's strong reference.
    public static unsafe Arc<T> __from_inner(void* raw) {
        // SAFETY: the caller transfers one owned strong reference.
        unsafe { return Arc<T>(raw as ArcInner<T>*); }
    }

    public const ref T value() const {
        if inner == null { throw InvalidOperationException(); }
        // SAFETY: inner points to a live block whose value was constructed.
        unsafe { return inner->value; }
    }

    public isize strong_count() const {
        if inner == null { return 0; }
        // SAFETY: inner points to a live control block.
        unsafe {
            return atomic_load<uint>(&inner->strong, MemoryOrder.Acquire) as isize;
        }
    }

    public isize weak_count() const {
        if inner == null { return 0; }
        // SAFETY: inner is live; the strong-lifetime token is hidden from the public count.
        unsafe {
            const uint weak_value = atomic_load<uint>(&inner->weak_refs, MemoryOrder.Acquire);
            return (weak_value - 1u) as isize;
        }
    }

    public WeakArc<T> downgrade() const {
        // SAFETY: inner is live while this strong handle exists; add one weak handle.
        unsafe {
            if inner == null { return WeakArc<T>.__from_inner(null); }
            const uint previous =
                atomic_fetch_add<uint>(&inner->weak_refs, 1u, MemoryOrder.Relaxed);
            if previous == 0xFFFFFFFFu { __rc_overflow(); }
            return WeakArc<T>.__from_inner(inner as void*);
        }
    }
}

public struct WeakArc<T> where T: sendable(T) & shareable(T) & movable(T) {
private:
    ArcInner<T>* inner;

    private WeakArc(ArcInner<T>* existing) {
        inner = existing;
    }

    private void __retain_weak(ArcInner<T>* raw) {
        if raw == null { return; }
        // SAFETY: raw points to a live control block; add one weak handle.
        unsafe {
            const uint previous =
                atomic_fetch_add<uint>(&raw->weak_refs, 1u, MemoryOrder.Relaxed);
            if previous == 0xFFFFFFFFu { __rc_overflow(); }
        }
    }

    private void __drop_weak(ArcInner<T>* raw) {
        if raw == null { return; }
        // SAFETY: raw points to a live control block with a weak handle held.
        unsafe {
            const uint previous =
                atomic_fetch_sub<uint>(&raw->weak_refs, 1u, MemoryOrder.AcqRel);
            if previous == 1u {
                free_object<ArcInner<T>>(raw);
            }
        }
    }

public:
    /// # Safety
    /// aw\ must be a live arc control block owned by the caller's weak handle.
    public static unsafe WeakArc<T> __from_inner(void* raw) {
        // SAFETY: the caller transfers one owned weak reference.
        unsafe { return WeakArc<T>(raw as ArcInner<T>*); }
    }

    public WeakArc(const ref WeakArc<T> other) {
        inner = other.inner;
        __retain_weak(inner);
    }

    public WeakArc(move WeakArc<T> other) {
        inner = other.inner;
        other.inner = null;
    }

    public void operator=(const ref WeakArc<T> other) {
        if (&other == this) { return; }
        ArcInner<T>* next = other.inner;
        __retain_weak(next);
        ArcInner<T>* previous = inner;
        inner = next;
        __drop_weak(previous);
    }

    public void operator=(move WeakArc<T> other) {
        if (&other == this) { return; }
        ArcInner<T>* previous = inner;
        inner = other.inner;
        other.inner = null;
        __drop_weak(previous);
    }

    public ~WeakArc() {
        ArcInner<T>* current = inner;
        inner = null;
        __drop_weak(current);
    }

    public Option<Arc<T>> upgrade() const {
        if inner == null { return None; }
        while true {
            uint observed = 0u;
            // SAFETY: inner is live while this weak handle exists.
            unsafe {
                observed = atomic_load<uint>(&inner->strong, MemoryOrder.Relaxed);
            }
            if observed == 0u { return None; }
            if observed == 0xFFFFFFFFu { __rc_overflow(); }
            uint expected = observed;
            bool taken = false;
            // SAFETY: CAS increments only a nonzero, non-maximum strong count.
            unsafe {
                taken = atomic_compare_exchange<uint>(&inner->strong, expected,
                                                      observed + 1u, MemoryOrder.Acquire,
                                                      MemoryOrder.Relaxed);
            }
            if taken {
                // SAFETY: the CAS added one strong reference on the live control block.
                unsafe { return Some(Arc<T>.__from_inner(inner as void*)); }
            }
        }
        return None;
    }

    public isize strong_count() const {
        if inner == null { return 0; }
        // SAFETY: inner points to a live control block.
        unsafe {
            return atomic_load<uint>(&inner->strong, MemoryOrder.Acquire) as isize;
        }
    }

    public isize weak_count() const {
        if inner == null { return 0; }
        // SAFETY: inner is live; subtract the strong-lifetime token while strong > 0.
        unsafe {
            const uint weak_value = atomic_load<uint>(&inner->weak_refs, MemoryOrder.Acquire);
            const uint strong = atomic_load<uint>(&inner->strong, MemoryOrder.Acquire);
            if strong > 0u { return (weak_value - 1u) as isize; }
            return weak_value as isize;
        }
    }
}

public struct Rc<T> where T: movable(T) {
private:
    RcInner<T>* inner;

    private Rc(RcInner<T>* existing) {
        inner = existing;
    }

    private void __drop_strong(RcInner<T>* raw) {
        if raw == null { return; }
        // SAFETY: raw points to a live control block with a strong reference held.
        unsafe {
            raw->strong = raw->strong - 1u;
            if raw->strong == 0u {
                destroy_at<T>(&raw->value);
                raw->weak_refs = raw->weak_refs - 1u;
                if raw->weak_refs == 0u {
                    free_object<RcInner<T>>(raw);
                }
            }
        }
    }

public:
    public Rc(T value) {
        RcInner<T>* storage = null;
        // SAFETY: alloc_object returns uninitialized storage aligned for RcInner<T>.
        unsafe { storage = alloc_object<RcInner<T>>(); }
        if storage == null { throw OutOfMemoryException(); }
        // SAFETY: initialize the control block fields.
        unsafe {
            storage->strong = 1u;
            storage->weak_refs = 1u;
        }
        // SAFETY: the value field is uninitialized raw storage owned by this block.
        unsafe {
            try {
                construct_at<T>(&storage->value, move value);
            } catch (Exception error) {
                free_object<RcInner<T>>(storage);
                throw;
            }
        }
        inner = storage;
    }

    public Rc(const ref Rc<T> other) {
        inner = other.inner;
        if inner == null { return; }
        // SAFETY: single-thread non-atomic strong count; overflow terminates.
        unsafe {
            if inner->strong == 0xFFFFFFFFu { __rc_overflow(); }
            inner->strong = inner->strong + 1u;
        }
    }

    public Rc(move Rc<T> other) {
        inner = other.inner;
        other.inner = null;
    }

    public void operator=(const ref Rc<T> other) {
        if (&other == this) { return; }
        RcInner<T>* next = other.inner;
        if next != null {
            // SAFETY: single-thread non-atomic strong count; overflow terminates.
            unsafe {
                if next->strong == 0xFFFFFFFFu { __rc_overflow(); }
                next->strong = next->strong + 1u;
            }
        }
        RcInner<T>* previous = inner;
        inner = next;
        __drop_strong(previous);
    }

    public void operator=(move Rc<T> other) {
        if (&other == this) { return; }
        RcInner<T>* previous = inner;
        inner = other.inner;
        other.inner = null;
        __drop_strong(previous);
    }

    public ~Rc() {
        RcInner<T>* current = inner;
        inner = null;
        __drop_strong(current);
    }

    /// # Safety
    /// aw\ must be a live rc control block owned by the caller's strong reference.
    public static unsafe Rc<T> __from_inner(void* raw) {
        // SAFETY: the caller transfers one owned strong reference.
        unsafe { return Rc<T>(raw as RcInner<T>*); }
    }

    public const ref T value() const {
        if inner == null { throw InvalidOperationException(); }
        // SAFETY: inner points to a live block whose value was constructed.
        unsafe { return inner->value; }
    }

    public isize strong_count() const {
        if inner == null { return 0; }
        // SAFETY: inner points to a live control block.
        unsafe { return inner->strong as isize; }
    }

    public isize weak_count() const {
        if inner == null { return 0; }
        // SAFETY: inner points to a live control block.
        unsafe { return (inner->weak_refs - 1u) as isize; }
    }

    public Weak<T> downgrade() const {
        RcInner<T>* raw = null;
        // SAFETY: strip the read-only view to update the non-atomic weak count.
        unsafe {
            raw = (inner as void*) as RcInner<T>*;
            if raw == null { return Weak<T>.__from_inner(null); }
            if raw->weak_refs == 0xFFFFFFFFu { __rc_overflow(); }
            raw->weak_refs = raw->weak_refs + 1u;
            return Weak<T>.__from_inner(raw as void*);
        }
    }
}

public struct Weak<T> where T: movable(T) {
private:
    RcInner<T>* inner;

    private Weak(RcInner<T>* existing) {
        inner = existing;
    }

    private void __drop_weak(RcInner<T>* raw) {
        if raw == null { return; }
        // SAFETY: raw points to a live control block with a weak handle held.
        unsafe {
            raw->weak_refs = raw->weak_refs - 1u;
            if raw->weak_refs == 0u {
                free_object<RcInner<T>>(raw);
            }
        }
    }

public:
    /// # Safety
    /// aw\ must be a live rc control block owned by the caller's weak handle.
    public static unsafe Weak<T> __from_inner(void* raw) {
        // SAFETY: the caller transfers one owned weak reference.
        unsafe { return Weak<T>(raw as RcInner<T>*); }
    }

    public Weak(const ref Weak<T> other) {
        inner = other.inner;
        if inner == null { return; }
        // SAFETY: single-thread non-atomic weak count; overflow terminates.
        unsafe {
            if inner->weak_refs == 0xFFFFFFFFu { __rc_overflow(); }
            inner->weak_refs = inner->weak_refs + 1u;
        }
    }

    public Weak(move Weak<T> other) {
        inner = other.inner;
        other.inner = null;
    }

    public void operator=(const ref Weak<T> other) {
        if (&other == this) { return; }
        RcInner<T>* next = other.inner;
        if next != null {
            // SAFETY: single-thread non-atomic weak count; overflow terminates.
            unsafe {
                if next->weak_refs == 0xFFFFFFFFu { __rc_overflow(); }
                next->weak_refs = next->weak_refs + 1u;
            }
        }
        RcInner<T>* previous = inner;
        inner = next;
        __drop_weak(previous);
    }

    public void operator=(move Weak<T> other) {
        if (&other == this) { return; }
        RcInner<T>* previous = inner;
        inner = other.inner;
        other.inner = null;
        __drop_weak(previous);
    }

    public ~Weak() {
        RcInner<T>* current = inner;
        inner = null;
        __drop_weak(current);
    }

    public Option<Rc<T>> upgrade() const {
        if inner == null { return None; }
        RcInner<T>* raw = null;
        // SAFETY: strip the read-only view to update the non-atomic strong count.
        unsafe {
            raw = (inner as void*) as RcInner<T>*;
            if raw->strong == 0u { return None; }
            if raw->strong == 0xFFFFFFFFu { __rc_overflow(); }
            raw->strong = raw->strong + 1u;
            return Some(Rc<T>.__from_inner(raw as void*));
        }
    }

    public isize strong_count() const {
        if inner == null { return 0; }
        // SAFETY: inner points to a live control block.
        unsafe { return inner->strong as isize; }
    }

    public isize weak_count() const {
        if inner == null { return 0; }
        // SAFETY: inner points to a live control block.
        unsafe {
            if inner->strong > 0u { return (inner->weak_refs - 1u) as isize; }
            return inner->weak_refs as isize;
        }
    }
}
