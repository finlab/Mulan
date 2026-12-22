// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

extern void* memcpy(void* destination, const void* source, usize count);

// std.mem — raw allocation primitives (S13.2, S15.3.R06).
// The Mulan allocator family uses the compiler runtime allocator; C allocator users go
// through cstd. `muc_rt_alloc` (zeroed) backs language `new`, while raw storage uses
// `muc_rt_alloc_uninit`; both share the same block header, alignment and free protocol.

extern void* muc_rt_alloc_uninit(usize size, usize align);
extern void muc_rt_free(void* pointer);

public void* mu_alloc(usize size) {
    // SAFETY: runtime returns null on failure (callers check, S14.3.R02); alignment is 16.
    unsafe { return muc_rt_alloc_uninit(size, 16); }
}

public void mu_free(void* pointer) {
    // SAFETY: the pointer must come from the Mulan runtime allocator and be freed once.
    unsafe { muc_rt_free(pointer); }
}

// Allocates `bytes` of raw storage aligned to `align` (a power of two). Failure raises
// OutOfMemoryError (S13.3.R01.2); release the block with `free_aligned`, never `mu_free`.
// The allocation goes through the runtime allocator, which supplies the alignment and
// private metadata (debug tracking); no preceding pointer slot is stored here.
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
    // SAFETY: validated isize size/alignment are passed as usize to the runtime allocator.
    unsafe {
        void* block = muc_rt_alloc_uninit(bytes as usize, align as usize);
        if block == null { throw OutOfMemoryError(); }
        return block;
    }
}

// Releases storage returned by `alloc_aligned`; `null` is a no-op.
/// # Safety
/// `pointer` must come from `alloc_aligned` and be freed exactly once with this function.
public unsafe void free_aligned(void* pointer) {
    if pointer == null { return; }
    // SAFETY: the runtime header records the original allocation and alignment.
    unsafe { muc_rt_free(pointer); }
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

// Internal compiler-recognized builtin (std.mem only): reinterprets a raw array block
// pointer as an owning `T[]` handle. The caller has already written the `{rc, len}` header
// and transfers ownership; this is not a source-language cast (`void* as T[]` stays
// rejected). Used by `GrowableBuffer.into_array`.
public builtin T[] array_from_block<T>(void* block);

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

// GrowableBuffer<T> — internal value-type collection buffer shared by containers/builders.
//
// It owns a contiguous block laid out like a `T[]` payload: `{rc, len}` header at block
// offsets 0/8, then element data at align_up(16, alignof(T)). Move-only; no borrow guard
// (containers layer guard policy in their state class). `into_array` writes the header and
// hands ownership to an array handle via the compiler-internal `array_from_block` builtin.
public nocopy struct GrowableBuffer<T> where T: movable(T) {
private:
    T* data_ptr;
    isize len;
    isize cap;

    // align_up(16, alignof(T)); alignof is a power of two so this equals max(16, align).
    private isize __data_offset() const {
        const isize alignment = alignof(T) as isize;
        if alignment > 16 { return alignment; }
        return 16;
    }

    private byte* __alloc_block(isize capacity) const {
        if capacity < 0 { throw OutOfMemoryError(); }
        const isize maximum = 0x7FFFFFFFFFFFFFFF as isize;
        const isize offset = __data_offset();
        const isize element = sizeof(T) as isize;
        if element > 0 and capacity > (maximum - offset) / element {
            throw OutOfMemoryError();
        }
        const isize bytes = offset + capacity * element;
        isize alignment = alignof(T) as isize;
        if alignment < 16 { alignment = 16; }
        void* block = null;
        // SAFETY: raw runtime allocation of `bytes` with array-compatible alignment.
        unsafe { block = muc_rt_alloc_uninit(bytes as usize, alignment as usize); }
        if block == null { throw OutOfMemoryError(); }
        // SAFETY: block is a non-null runtime allocation.
        unsafe { return block as byte*; }
    }

    /// # Safety
    /// `data_ptr` must be null or point into a block allocated by this buffer's
    /// array-layout allocator at the fixed data offset for T.
    private unsafe byte* __block_pointer() const {
        // SAFETY: data_ptr points into a block at the fixed array data offset.
        unsafe { return (data_ptr as byte*) - __data_offset(); }
    }

    private void __release_block() {
        // SAFETY: releases the block currently owned by this buffer.
        unsafe {
            if data_ptr != null { muc_rt_free(__block_pointer() as void*); }
        }
        data_ptr = null;
        cap = 0;
    }

    private void __destroy_elements() {
        // SAFETY: destroys each constructed slot in [0, len).
        unsafe {
            isize i = 0;
            while i < len { destroy_at<T>(data_ptr + i); i += 1; }
        }
        len = 0;
    }

    private isize __grow_capacity(isize needed) const {
        if needed < 0 { throw OutOfMemoryError(); }
        const isize maximum = 0x7FFFFFFFFFFFFFFF as isize;
        const isize element_size = sizeof(T) as isize;
        if element_size > 0 and needed > maximum / element_size {
            throw OutOfMemoryError();
        }
        isize capacity = cap;
        if capacity < 4 { capacity = 4; }
        while capacity < needed {
            if capacity > maximum / 2 { return needed; }
            capacity *= 2;
        }
        return capacity;
    }

    // POD relocation: one memcpy; no element hooks to run.
    private void __reallocate(isize new_cap) where T: is_pod(T) {
        byte* fresh_block = __alloc_block(new_cap);
        T* fresh = null;
        // SAFETY: fresh_block has new_cap array slots; POD elements copy by memcpy.
        unsafe {
            fresh = (fresh_block + __data_offset()) as T*;
            if len > 0 {
                memcpy(fresh as void*, data_ptr as const void*,
                       (len * sizeof(T)) as usize);
            }
            if data_ptr != null { muc_rt_free(__block_pointer() as void*); }
        }
        data_ptr = fresh;
        cap = new_cap;
    }

    // Moves the first `len` elements into fresh storage of `new_cap` slots and frees the
    // old block. On a throwing element move, the fresh partial storage is cleaned up and
    // the old container remains valid (some elements may be moved-from).
    private void __reallocate(isize new_cap) {
        byte* fresh_block = null;
        T* fresh = null;
        isize constructed = 0;
        try {
            fresh_block = __alloc_block(new_cap);
            // SAFETY: fresh_block is a live array-layout block with new_cap slots.
            unsafe { fresh = (fresh_block + __data_offset()) as T*; }
            while constructed < len {
                // SAFETY: constructed < len <= new_cap; source slot is constructed.
                unsafe {
                    construct_at<T>(fresh + constructed, move *(data_ptr + constructed));
                }
                constructed += 1;
            }
        } catch (Error e) {
            // SAFETY: fresh holds `constructed` move-constructed elements; old stays valid.
            unsafe {
                isize i = 0;
                while i < constructed { destroy_at<T>(fresh + i); i += 1; }
                if fresh_block != null { muc_rt_free(fresh_block as void*); }
            }
            throw;
        } catch (Exception e) {
            // SAFETY: fresh holds `constructed` move-constructed elements; old stays valid.
            unsafe {
                isize i = 0;
                while i < constructed { destroy_at<T>(fresh + i); i += 1; }
                if fresh_block != null { muc_rt_free(fresh_block as void*); }
            }
            throw;
        }
        // SAFETY: all live elements moved into fresh; release the old slots and block.
        unsafe {
            isize i = 0;
            while i < len { destroy_at<T>(data_ptr + i); i += 1; }
            if data_ptr != null { muc_rt_free(__block_pointer() as void*); }
            data_ptr = fresh;
            cap = new_cap;
        }
    }

public:
    public GrowableBuffer() {
        data_ptr = null;
        len = 0;
        cap = 0;
    }

    public GrowableBuffer(isize capacity) {
        data_ptr = null;
        len = 0;
        cap = 0;
        if capacity < 0 { throw InvalidOperationError(); }
        if capacity == 0 { return; }
        byte* block = __alloc_block(capacity);
        // SAFETY: block is a live array-layout block with `capacity` raw slots.
        unsafe { data_ptr = (block + __data_offset()) as T*; }
        cap = capacity;
    }

    public GrowableBuffer(move GrowableBuffer<T> other) {
        data_ptr = other.data_ptr;
        len = other.len;
        cap = other.cap;
        other.data_ptr = null;
        other.len = 0;
        other.cap = 0;
    }

    public void operator=(move GrowableBuffer<T> other) {
        if &other == this { return; }
        __destroy_elements();
        __release_block();
        data_ptr = other.data_ptr;
        len = other.len;
        cap = other.cap;
        other.data_ptr = null;
        other.len = 0;
        other.cap = 0;
    }

    public ~GrowableBuffer() {
        __destroy_elements();
        __release_block();
    }

    public isize length() const { return len; }
    public isize capacity() const { return cap; }
    public bool is_empty() const { return len == 0; }

    public void reserve(isize additional) {
        if additional < 0 { throw InvalidOperationError(); }
        const isize maximum = 0x7FFFFFFFFFFFFFFF as isize;
        if additional > maximum - len { throw OutOfMemoryError(); }
        const isize needed = len + additional;
        if needed <= cap { return; }
        __reallocate(__grow_capacity(needed));
    }

    public bool try_reserve(isize additional) {
        try {
            reserve(additional);
        } catch (OutOfMemoryError e) {
            return false;
        } catch (InvalidOperationError e) {
            return false;
        }
        return true;
    }

    public void shrink_to_fit() {
        if cap == len { return; }
        if len == 0 {
            __release_block();
            return;
        }
        __reallocate(len);
    }

    public void clear() {
        // SAFETY: destroys each constructed slot; block storage is kept.
        unsafe {
            isize i = 0;
            while i < len { destroy_at<T>(data_ptr + i); i += 1; }
        }
        len = 0;
    }

    public void truncate(isize new_length) {
        if new_length < 0 { throw IndexError(); }
        if new_length >= len { return; }
        // SAFETY: destroys slots [new_length, len).
        unsafe {
            isize i = new_length;
            while i < len { destroy_at<T>(data_ptr + i); i += 1; }
        }
        len = new_length;
    }

    public void push_back(T value) {
        if len == cap {
            const isize maximum = 0x7FFFFFFFFFFFFFFF as isize;
            if len >= maximum { throw OutOfMemoryError(); }
            __reallocate(__grow_capacity(len + 1));
        }
        // SAFETY: len < cap and slot len is uninitialized raw storage.
        unsafe { construct_at<T>(data_ptr + len, move value); }
        len += 1;
    }

    // Bulk append (copy) of POD elements: one capacity check and one memcpy.
    public void append(const T[] values) where T: is_pod(T) {
        if values == null { return; }
        const isize count = values.length();
        if count == 0 { return; }
        // SAFETY: values.ptr() is readable for count POD elements; append_pod copies them.
        unsafe { append_pod(values.ptr(), count); }
    }

    // Bulk append (copy) of hook-bearing value elements.
    public void append(const T[] values) where T: copyable(T) & is_value(T) {
        if values == null { return; }
        const isize count = values.length();
        if count == 0 { return; }
        reserve(count);
        isize added = 0;
        try {
            while added < count {
                T item = values[added];
                // SAFETY: reserve provided count slots; move the copy into values[len+added].
                unsafe { construct_at<T>(data_ptr + len + added, move item); }
                added += 1;
            }
        } catch (Error e) {
            // SAFETY: destroy the partially appended prefix; len is unchanged.
            unsafe {
                isize i = 0;
                while i < added { destroy_at<T>(data_ptr + len + i); i += 1; }
            }
            throw;
        } catch (Exception e) {
            // SAFETY: destroy the partially appended prefix; len is unchanged.
            unsafe {
                isize i = 0;
                while i < added { destroy_at<T>(data_ptr + len + i); i += 1; }
            }
            throw;
        }
        len += count;
    }

    // Bulk append (copy) of reference-storage handle elements (mutable array source).
    public void append(T[] values) where T: copyable(T) & is_reference(T) {
        if values == null { return; }
        const isize count = values.length();
        if count == 0 { return; }
        reserve(count);
        isize added = 0;
        try {
            while added < count {
                T item = values[added];
                // SAFETY: reserve provided count slots; move the copy into values[len+added].
                unsafe { construct_at<T>(data_ptr + len + added, move item); }
                added += 1;
            }
        } catch (Error e) {
            // SAFETY: destroy the partially appended prefix; len is unchanged.
            unsafe {
                isize i = 0;
                while i < added { destroy_at<T>(data_ptr + len + i); i += 1; }
            }
            throw;
        } catch (Exception e) {
            // SAFETY: destroy the partially appended prefix; len is unchanged.
            unsafe {
                isize i = 0;
                while i < added { destroy_at<T>(data_ptr + len + i); i += 1; }
            }
            throw;
        }
        len += count;
    }

    /// # Safety
    /// `source` must be readable for `count` POD elements and must not overlap this
    /// buffer's storage.
    public unsafe void append_pod(const T* source, isize count) where T: is_pod(T) {
        if count < 0 { throw InvalidOperationError(); }
        if count == 0 { return; }
        if source == null { throw NullReferenceError(); }
        reserve(count);
        // SAFETY: reserve provides count slots; memcpy copies count POD elements.
        unsafe {
            memcpy((data_ptr + len) as void*, source as const void*,
                   (count * sizeof(T)) as usize);
        }
        len += count;
    }

    public Option<T> pop_back() {
        if len == 0 { return None; }
        const isize last = len - 1;
        // SAFETY: last < len; moves the element out of its slot.
        Option<T> result = unsafe { Some(move *(data_ptr + last)) };
        // SAFETY: the slot is moved-from; destroy it before shrinking the length.
        unsafe { destroy_at<T>(data_ptr + last); }
        len = last;
        return move result;
    }

    public void insert_at(isize index, T value) {
        if index < 0 or index > len { throw IndexError(); }
        if len == cap {
            const isize maximum = 0x7FFFFFFFFFFFFFFF as isize;
            if len >= maximum { throw OutOfMemoryError(); }
            __reallocate(__grow_capacity(len + 1));
        }
        if index == len {
            // SAFETY: slot len is uninitialized raw storage within capacity.
            unsafe { construct_at<T>(data_ptr + len, move value); }
            len += 1;
            return;
        }
        // SAFETY: move-construct the last element into the fresh slot at len.
        unsafe { construct_at<T>(data_ptr + len, move *(data_ptr + len - 1)); }
        isize i = len - 1;
        try {
            while i > index {
                // SAFETY: slots i-1 and i are constructed; shift right by move assignment.
                unsafe { data_ptr[i] = move data_ptr[i - 1]; }
                i -= 1;
            }
            // SAFETY: slot index is constructed; move the new value into it.
            unsafe { data_ptr[index] = move value; }
        } catch (Error e) {
            // SAFETY: provisional slot len was constructed; earlier slots stay constructed.
            unsafe { destroy_at<T>(data_ptr + len); }
            throw;
        } catch (Exception e) {
            // SAFETY: provisional slot len was constructed; earlier slots stay constructed.
            unsafe { destroy_at<T>(data_ptr + len); }
            throw;
        }
        len += 1;
    }

    public T remove_at(isize index) {
        if index < 0 or index >= len { throw IndexError(); }
        // SAFETY: index < len; moves the element out of its slot.
        T removed = unsafe { move *(data_ptr + index) };
        isize i = index;
        while i + 1 < len {
            // SAFETY: slots i and i+1 are constructed; shift left by move assignment.
            unsafe { data_ptr[i] = move data_ptr[i + 1]; }
            i += 1;
        }
        // SAFETY: the last slot is constructed (moved-from); destroy it.
        unsafe { destroy_at<T>(data_ptr + len - 1); }
        len -= 1;
        return move removed;
    }

    public T swap_remove_at(isize index) {
        if index < 0 or index >= len { throw IndexError(); }
        const isize last = len - 1;
        // SAFETY: index < len; moves the element out of its slot.
        T removed = unsafe { move *(data_ptr + index) };
        if index != last {
            // SAFETY: slots index and last are constructed; move the last element in.
            unsafe { data_ptr[index] = move data_ptr[last]; }
        }
        // SAFETY: destroys the last slot (moved-from when index != last).
        unsafe { destroy_at<T>(data_ptr + last); }
        len = last;
        return move removed;
    }

    public void retain(delegate (const ref T) => bool predicate) {
        if len == 0 { return; }
        const isize old_len = len;
        byte* fresh_block = null;
        T* fresh = null;
        isize written = 0;
        isize read_index = 0;
        try {
            fresh_block = __alloc_block(old_len);
            // SAFETY: fresh_block has old_len raw slots.
            unsafe { fresh = (fresh_block + __data_offset()) as T*; }
            while read_index < old_len {
                bool keep = false;
                // SAFETY: read_index < old_len; slot is constructed.
                unsafe { keep = predicate(data_ptr[read_index]); }
                if keep {
                    // SAFETY: fresh has old_len slots; written <= read_index < old_len.
                    unsafe {
                        construct_at<T>(fresh + written, move *(data_ptr + read_index));
                    }
                    written += 1;
                }
                read_index += 1;
            }
        } catch (Error e) {
            // SAFETY: cleans up the partially built fresh buffer; old slots stay valid.
            unsafe {
                isize j = 0;
                while j < written { destroy_at<T>(fresh + j); j += 1; }
                if fresh_block != null { muc_rt_free(fresh_block as void*); }
            }
            throw;
        } catch (Exception e) {
            // SAFETY: cleans up the partially built fresh buffer; old slots stay valid.
            unsafe {
                isize j = 0;
                while j < written { destroy_at<T>(fresh + j); j += 1; }
                if fresh_block != null { muc_rt_free(fresh_block as void*); }
            }
            throw;
        }
        // SAFETY: survivors moved into fresh; destroy every old slot and free old block.
        unsafe {
            isize j = 0;
            while j < old_len { destroy_at<T>(data_ptr + j); j += 1; }
            if data_ptr != null { muc_rt_free(__block_pointer() as void*); }
            data_ptr = fresh;
            len = written;
            cap = written;
        }
    }

    public GrowableBuffer<T> split_off(isize index) {
        if index < 0 or index > len { throw IndexError(); }
        const isize tail = len - index;
        GrowableBuffer<T> result = GrowableBuffer<T>(tail);
        isize i = 0;
        while i < tail {
            // SAFETY: source slot index+i is constructed; result has tail raw slots.
            unsafe {
                construct_at<T>(result.data_ptr + i, move *(data_ptr + index + i));
            }
            result.len = i + 1;
            i += 1;
        }
        // SAFETY: destroys the moved-from tail slots of this buffer.
        unsafe {
            isize j = index;
            while j < len { destroy_at<T>(data_ptr + j); j += 1; }
        }
        len = index;
        return move result;
    }

    public GrowableBuffer<T> clone() const where T: copyable(T) {
        GrowableBuffer<T> copy = GrowableBuffer<T>(len);
        isize i = 0;
        while i < len {
            // SAFETY: copy has len raw slots; copies slot i.
            unsafe { construct_at<T>(copy.data_ptr + i, data_ptr[i]); }
            copy.len = i + 1;
            i += 1;
        }
        return move copy;
    }

    public T[] to_array() const where T: is_pod(T) & has_default(T) {
        T[] result = new T[len];
        if len == 0 { return move result; }
        // SAFETY: result has len POD slots; source is readable for len elements.
        unsafe {
            memcpy(result.ptr() as void*, data_ptr as const void*,
                   (len * sizeof(T)) as usize);
        }
        return move result;
    }

    public T[] to_array() const where T: copyable(T) & (has_default(T) | is_reference(T)) {
        T[] result = new T[len];
        isize i = 0;
        while i < len {
            // SAFETY: i < len; source slot constructed; result[i] in bounds.
            unsafe { result[i] = data_ptr[i]; }
            i += 1;
        }
        return move result;
    }

    // Hands the entire block to a `T[]` handle without copying: writes the array header
    // (`rc = 1`, `length = len`) and adopts the block through the compiler-internal
    // builtin. The buffer is emptied; ownership (and eventual destruction) moves to `T[]`.
    public T[] into_array() move {
        // SAFETY: block layout matches T[] and ownership transfers; empty block has no elements.
        unsafe {
            byte* block = null;
            if data_ptr == null {
                block = __alloc_block(0);
            } else {
                block = __block_pointer();
            }
            isize* header = block as isize*;
            header[0] = 1;
            header[1] = len;
            T[] result = array_from_block<T>(block as void*);
            data_ptr = null;
            len = 0;
            cap = 0;
            return move result;
        }
    }

    public Option<T> first() const where T: copyable(T) {
        if len == 0 { return None; }
        // SAFETY: slot 0 is constructed.
        unsafe { return Some(data_ptr[0]); }
    }

    public Option<T> last() const where T: copyable(T) {
        if len == 0 { return None; }
        // SAFETY: slot len-1 is constructed.
        unsafe { return Some(data_ptr[len - 1]); }
    }

    public Option<T> find(delegate (const ref T) => bool predicate) const
        where T: copyable(T) {
        isize i = 0;
        while i < len {
            bool keep = false;
            // SAFETY: i < len; slot is constructed.
            unsafe { keep = predicate(data_ptr[i]); }
            if keep {
                // SAFETY: i < len; copies the matched element out.
                unsafe { return Some(data_ptr[i]); }
            }
            i += 1;
        }
        return None;
    }

    public const ref T __at(isize index) const {
        if index < 0 or index >= len { throw IndexError(); }
        // SAFETY: bounds checked above.
        unsafe { return data_ptr[index]; }
    }

    public ref T __at_mut(isize index) {
        if index < 0 or index >= len { throw IndexError(); }
        // SAFETY: bounds checked above.
        unsafe { return data_ptr[index]; }
    }

    /// # Safety
    /// The caller must guarantee the index is in bounds and no structural modification
    /// occurs while the returned pointer aliases the element storage.
    public unsafe T* __raw_data() const {
        return data_ptr;
    }
}
