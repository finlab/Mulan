// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

// std.atomic — atomic scalars, memory orders, and the safe Atomic<T> wrapper.
// See spec/lib_spec/atomic-api.md and 16-concurrency.md S16.1.R05.
//
// The primitives (`atomic_*`) and `spin_hint` are compiler builtins: the HIR builder
// validates the operand type and the compile-time-constant memory order and lowers them
// directly to LLVM atomic instructions. `Atomic<T>` methods are recognized by the compiler
// on `Atomic` receivers (the bodies below are unreachable placeholders that keep the
// declared surface and signatures visible to the language).

public enum MemoryOrder {
    Relaxed,
    Acquire,
    Release,
    AcqRel,
    SeqCst,
}

// SAFETY: caller guarantees `address` is naturally aligned for T and points to a valid
// single atomic slot; concurrent non-atomic access to the same storage is UB.
public builtin T atomic_load<T>(const T* address, MemoryOrder order) where T: atomic_scalar(T);

public builtin void atomic_store<T>(T* address, T value, MemoryOrder order)
    where T: atomic_scalar(T);

public builtin T atomic_swap<T>(T* address, T value, MemoryOrder order)
    where T: atomic_scalar(T);

public builtin bool atomic_compare_exchange<T>(T* address, ref T expected, T desired,
                                               MemoryOrder success, MemoryOrder failure)
    where T: atomic_scalar(T);

public builtin bool atomic_compare_exchange_weak<T>(T* address, ref T expected, T desired,
                                                    MemoryOrder success, MemoryOrder failure)
    where T: atomic_scalar(T);

public builtin T atomic_fetch_add<T>(T* address, T value, MemoryOrder order)
    where T: atomic_integer(T);
public builtin T atomic_fetch_sub<T>(T* address, T value, MemoryOrder order)
    where T: atomic_integer(T);
public builtin T atomic_fetch_and<T>(T* address, T value, MemoryOrder order)
    where T: atomic_integer(T);
public builtin T atomic_fetch_or<T>(T* address, T value, MemoryOrder order)
    where T: atomic_integer(T);
public builtin T atomic_fetch_xor<T>(T* address, T value, MemoryOrder order)
    where T: atomic_integer(T);

public builtin void atomic_fence(MemoryOrder order);

// Spin-wait hint: `pause` on x86_64, `yield` on AArch64, a no-op elsewhere.
public builtin void spin_hint();

// A naturally aligned single-slot atomic value. `sizeof(Atomic<T>) == sizeof(T)` and
// `alignof(Atomic<T>) == alignof(T)` follow from the single field. Move-only (`nocopy`);
// all methods are `const` (internal mutability by the library-type contract, 16
// S16.1.R06.6) and lower to the builtins above.
public nocopy struct Atomic<T> where T: atomic_scalar(T) {
private:
    T value;

public:
    public Atomic(T initial) {
        value = initial;
    }

    public T load(MemoryOrder order) const {
        throw InvalidOperationException();
    }

    public void store(T desired, MemoryOrder order) const {
        throw InvalidOperationException();
    }

    public T swap(T desired, MemoryOrder order) const {
        throw InvalidOperationException();
    }

    public bool compare_exchange(ref T expected, T desired, MemoryOrder success,
                                 MemoryOrder failure) const {
        throw InvalidOperationException();
    }

    public T fetch_add(T amount, MemoryOrder order) const where T: atomic_integer(T) {
        throw InvalidOperationException();
    }

    public T fetch_sub(T amount, MemoryOrder order) const where T: atomic_integer(T) {
        throw InvalidOperationException();
    }

    public T fetch_and(T mask, MemoryOrder order) const where T: atomic_integer(T) {
        throw InvalidOperationException();
    }

    public T fetch_or(T mask, MemoryOrder order) const where T: atomic_integer(T) {
        throw InvalidOperationException();
    }

    public T fetch_xor(T mask, MemoryOrder order) const where T: atomic_integer(T) {
        throw InvalidOperationException();
    }
}
