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

// Allocates `bytes` of raw storage aligned to `align` (a power of two). Failure raises
// OutOfMemoryError (S13.3.R01.2); release the block with `free_aligned`, never `mu_free`.
// The block stores the allocator's original pointer in the slot just before the returned
// address, so freeing needs no separate size/alignment (S13.3.R02.2).
/// # Safety
/// `align` must be a power of two; the storage is uninitialized and must be constructed
/// before it is read.
public unsafe void* alloc_aligned(isize bytes, isize align) {
    if bytes < 0 {
        throw InvalidOperationError();
    }
    if align <= 0 or (align & (align - 1)) != 0 {
        throw InvalidOperationError();
    }
    // SAFETY: raw byte arithmetic stays inside the over-allocated block.
    unsafe {
        usize alignment = align as usize;
        usize header = sizeof(void*) as usize;
        if bytes as usize > 0x7FFFFFFFFFFFFFFF as usize - alignment - header {
            throw ArithmeticError();
        }
        void* raw = mu_alloc(bytes as usize + alignment + header);
        if raw == null { throw OutOfMemoryError(); }
        ulong start = raw as ulong + header as ulong;
        ulong mask = alignment as ulong - 1;
        ulong aligned = (start + mask) & ~mask;
        void** slot = (aligned - header as ulong) as void**;
        *slot = raw;
        return aligned as void*;
    }
}

// Releases storage returned by `alloc_aligned`; `null` is a no-op.
/// # Safety
/// `pointer` must come from `alloc_aligned` and be freed exactly once with this function.
public unsafe void free_aligned(void* pointer) {
    if pointer == null { return; }
    // SAFETY: alloc_aligned put the allocator's original pointer in the preceding slot.
    unsafe {
        void** slot = pointer as void**;
        void* raw = *(slot - 1);
        mu_free(raw);
    }
}

// Allocates uninitialized storage for one `T`, including array types such as `T[2][4]`.
// The caller initializes the object and releases the storage with `free_object<T>`.
/// # Safety
/// The returned storage is uninitialized and must be constructed before it is read.
public unsafe T* alloc_object<T>() where T: is_value(T) | is_reference(T) {
    if sizeof(T) == 0 {
        // Zero-sized objects need no storage; return a non-null, aligned pointer that is
        // never dereferenced for a memory access (00 decision 107).
        return alignof(T) as T*;
    }
    // SAFETY: raw storage of `sizeof(T)` bytes; the caller initializes the object.
    unsafe {
        if alignof(T) > 16 {
            return alloc_aligned(sizeof(T), alignof(T)) as T*;
        }
        return mu_alloc(sizeof(T) as usize) as T*;
    }
}

// Frees storage returned by `alloc_object<T>`; storage only, no destructor (C `free`).
/// # Safety
/// `pointer` must come from `alloc_object<T>` and be freed exactly once.
public unsafe void free_object<T>(T* pointer) where T: is_value(T) | is_reference(T) {
    if sizeof(T) == 0 { return; }
    // SAFETY: the pointer must come from alloc_object<T> and be freed exactly once.
    unsafe {
        if alignof(T) > 16 {
            free_aligned(pointer as void*);
            return;
        }
        mu_free(pointer as void*);
    }
}

// Placement construction/destruction. These are compiler builtins: `construct_at`
// constructs one value into raw storage (default form or moving the given value), and
// `destroy_at` runs the destructor without releasing storage. The default form zeroes the
// storage before running the constructor so managed fields never release garbage.
public builtin T* construct_at<T>(T* pointer);
public builtin T* construct_at<T>(T* pointer, move T value);
public builtin void destroy_at<T>(T* pointer);

// Allocates raw storage for `n` values of T. No construction, no zero initialization.
/// # Safety
/// The returned storage is uninitialized; the caller constructs the elements before use.
public unsafe T* alloc_object_array<T>(isize n) where T: is_value(T) | is_reference(T) {
    if n < 0 { throw InvalidOperationError(); }
    if n == 0 { return null; }
    if sizeof(T) == 0 {
        // All elements share one canonical aligned address; no storage is allocated.
        return alignof(T) as T*;
    }
    isize element = sizeof(T) as isize;
    if element <= 0 or n > (0x7FFFFFFFFFFFFFFF as isize) / element {
        throw ArithmeticError();
    }
    isize bytes = n * element;
    // SAFETY: raw storage of `bytes`; the caller initializes the objects.
    unsafe {
        void* raw = null;
        if alignof(T) > 16 {
            raw = alloc_aligned(bytes, alignof(T));
        } else {
            raw = mu_alloc(bytes as usize);
            if raw == null { throw OutOfMemoryError(); }
        }
        return raw as T*;
    }
}

// Frees storage returned by `alloc_object_array<T>`; storage only, no destructor.
/// # Safety
/// `pointer` must come from `alloc_object_array<T>` and be freed exactly once.
public unsafe void free_object_array<T>(T* pointer, isize n) where T: is_value(T) | is_reference(T) {
    if pointer == null or sizeof(T) == 0 { return; }
    // SAFETY: the pointer must come from alloc_object_array<T> and be freed exactly once.
    unsafe {
        if alignof(T) > 16 {
            free_aligned(pointer as void*);
            return;
        }
        mu_free(pointer as void*);
    }
}

// Allocates and default-constructs one T (or a static array T[N]).
public T* new_object<T>() where T: is_value(T) & has_default(T) {
    T* pointer = null;
    // SAFETY: the pointer is only used for the matching construct/free pair below.
    unsafe { pointer = alloc_object<T>(); }
    if pointer == null { throw OutOfMemoryError(); }
    try {
        // SAFETY: pointer came from alloc_object<T> and is aligned raw storage.
        unsafe { return construct_at<T>(pointer); }
    } catch (Error e) {
        // SAFETY: the object was not constructed; only the storage is released.
        unsafe { free_object<T>(pointer); }
        throw;
    } catch (Exception e) {
        // SAFETY: the object was not constructed; only the storage is released.
        unsafe { free_object<T>(pointer); }
        throw;
    }
}

// Destroys the object and releases its storage.
public void delete_object<T>(T* pointer) where T: is_value(T) {
    if pointer == null { return; }
    // SAFETY: pointer came from new_object and has not been destroyed yet.
    unsafe { destroy_at<T>(pointer); }
    // SAFETY: storage came from alloc_object and is released exactly once here.
    unsafe { free_object<T>(pointer); }
}

// Allocates and default-constructs n values. On failure, already constructed elements are
// destroyed and the storage is released.
public T* new_object_array<T>(isize n) where T: is_value(T) & has_default(T) {
    if n < 0 { throw InvalidOperationError(); }
    if n == 0 { return null; }
    T* pointer = null;
    // SAFETY: raw storage for n values; the loop constructs them below.
    unsafe { pointer = alloc_object_array<T>(n); }
    isize constructed = 0;
    try {
        while constructed < n {
            // SAFETY: pointer + constructed stays inside the allocated block.
            unsafe { construct_at<T>(pointer + constructed); }
            constructed += 1;
        }
    } catch (Error e) {
        isize i = 0;
        while i < constructed {
            // SAFETY: i < constructed, so pointer + i stays inside the block.
            unsafe { destroy_at<T>(pointer + i); }
            i += 1;
        }
        // SAFETY: storage came from alloc_object_array and is released exactly once.
        unsafe { free_object_array<T>(pointer, n); }
        throw;
    } catch (Exception e) {
        isize i = 0;
        while i < constructed {
            // SAFETY: i < constructed, so pointer + i stays inside the block.
            unsafe { destroy_at<T>(pointer + i); }
            i += 1;
        }
        // SAFETY: storage came from alloc_object_array and is released exactly once.
        unsafe { free_object_array<T>(pointer, n); }
        throw;
    }
    return pointer;
}

// Destroys n values and releases their storage.
public void delete_object_array<T>(T* pointer, isize n) where T: is_value(T) {
    if pointer == null { return; }
    isize i = 0;
    while i < n {
        // SAFETY: i < n, so pointer + i stays inside the block.
        unsafe { destroy_at<T>(pointer + i); }
        i += 1;
    }
    // SAFETY: storage came from alloc_object_array and is released exactly once.
    unsafe { free_object_array<T>(pointer, n); }
}

// Element-wise fill: every element is assigned through the language, so a managed element
// is retained/released exactly like a hand-written `dst[i] = value`.
public void fill<T>(T[] dst, T value) {
    if dst == null { return; }
    for i in 0..dst.length() {
        dst[i] = value;
    }
}

// Element-wise copy from `src` into `dst`. A destination shorter than the source raises
// `IndexError` at the first out-of-range index (S02.2.R04.6).
public void copy<T>(T[] dst, const T[] src) {
    if src == null or dst == null { return; }
    for i in 0..src.length() {
        dst[i] = src[i];
    }
}

// Element-wise copy between static arrays of the same shape (C arrays are not assignable).
public void copy_static<T, N: isize>(ref T[N] dst, const ref T[N] src) {
    for i in 0..N {
        dst[i] = src[i];
    }
}

// Rounds `value` up to the next multiple of `alignment`. The alignment must be a positive
// power of two; anything else raises `InvalidOperationError`. Rounding past the isize
// maximum raises `ArithmeticError` in every profile.
public isize align_up(isize value, isize alignment) {
    if alignment <= 0 or (alignment & (alignment - 1)) != 0 {
        throw InvalidOperationError();
    }
    isize mask = alignment - 1;
    if value > (0x7FFFFFFFFFFFFFFF as isize) - mask {
        throw ArithmeticError();
    }
    return (value + mask) & ~mask;
}

// Moves the value out of a slot; the call site writes `take(move slot)`, so the place is
// moved-from on every exit path, including exceptional ones (S13.3.R04.4).
// `nothrow_moveable(T)` keeps the safe signature.
public T take<T>(move T slot) where T: nothrow_moveable(T) {
    return move slot;
}

// Moves the old value out and refills the slot with `T()`; the caller stays initialized.
public T take_or_default<T>(
    ref T slot) where T: has_default(T) & nothrow_default(T) & nothrow_moveable(T) {
    // SAFETY: the predicates guarantee the move and the refill cannot throw.
    unsafe {
        T old = move slot;
        slot = T();
        return move old;
    }
}

// Writes `value` into the slot and returns what the slot held.
public T replace<T>(ref T slot, T value) where T: nothrow_assignable(T) {
    // SAFETY: nothrow_assignable(T) guarantees the write cannot throw.
    unsafe {
        T old = move slot;
        slot = move value;
        return move old;
    }
}
