// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

// std.mem — raw allocation primitives (S13.2, S15.3.R06).
// The Mulan allocator family uses `mu_*` names; C allocator users go through `cstd`.

extern void* malloc(usize size);
extern void free(void* pointer);

public void* mu_alloc(usize size) {
    // SAFETY: the C allocator returns null on failure; callers must check (S14.3.R02).
    unsafe { return malloc(size); }
}

public void mu_free(void* pointer) {
    // SAFETY: the pointer must come from mu_alloc/malloc and be freed exactly once.
    unsafe { free(pointer); }
}

// Allocates uninitialized storage for one `T`, including array types such as `T[2][4]`.
// The caller initializes the object and releases the storage with `free_object<T>`.
public T* alloc_object<T>() {
    // SAFETY: raw storage of `sizeof(T)` bytes; the caller initializes the object.
    unsafe { return mu_alloc(sizeof(T) as usize) as T*; }
}

// Frees storage returned by `alloc_object<T>`; storage only, no destructor (C `free`).
public void free_object<T>(T* pointer) {
    // SAFETY: the pointer must come from alloc_object<T> and be freed exactly once.
    unsafe { mu_free(pointer as void*); }
}

// Element-wise fill: every element is assigned through the language, so a managed element
// is retained/released exactly like a hand-written `dst[i] = value`.
public void fill<T>(T[] dst, T value) {
    for i in 0 as isize..dst.length() {
        dst[i] = value;
    }
}

// Element-wise copy from `src` into `dst`. A destination shorter than the source raises
// `IndexError` at the first out-of-range index (S02.2.R04.6).
public void copy<T>(T[] dst, T[] src) {
    for i in 0 as isize..src.length() {
        dst[i] = src[i];
    }
}

// Element-wise copy between static arrays of the same shape (C arrays are not assignable).
public void copy_static<T, N: isize>(ref T[N] dst, const ref T[N] src) {
    for i in 0 as isize..N {
        dst[i] = src[i];
    }
}

// Rounds `value` up to the next multiple of `alignment`. The alignment must be a positive
// power of two; anything else raises `InvalidOperationError`.
public isize align_up(isize value, isize alignment) {
    if alignment <= 0 or (alignment & (alignment - 1)) != 0 {
        throw InvalidOperationError();
    }
    return (value + alignment - 1) & ~(alignment - 1);
}

// Moves the value out of a slot; the call site writes `take(move slot)`, so the place is
// moved-from on every exit path, including exceptional ones (S13.3.R04.4).
// `nothrow_moveable(T)` keeps the safe signature.
public T take<T: nothrow_moveable(T)>(move T slot) {
    return move slot;
}

// Moves the old value out and refills the slot with `T()`; the caller stays initialized.
public T take_or_default<T: has_default(T) & nothrow_default(T) & nothrow_moveable(T)>(
    ref T slot) {
    // SAFETY: the predicates guarantee the move and the refill cannot throw.
    unsafe {
        T old = move slot;
        slot = T();
        return move old;
    }
}

// Writes `value` into the slot and returns what the slot held.
public T replace<T: nothrow_assignable(T)>(ref T slot, T value) {
    // SAFETY: nothrow_assignable(T) guarantees the write cannot throw.
    unsafe {
        T old = move slot;
        slot = move value;
        return move old;
    }
}
