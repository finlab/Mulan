// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.mem;
use std.cursors;
use std.borrow;

// std.deque — growable double-ended queue over a ring buffer, class handle semantics.
//
// `Deque<T>` is a class handle like `Vector<T>`: copying a handle retains it and shares
// the same elements; `clone()` makes an independent copy. Storage is one ring block in
// the shared `DequeState<T>`: the front element sits at `head` and logical index i maps
// to physical slot (head + i) mod capacity, so push_front/pop_front/push_back/pop_back
// only touch end slots and never move other elements. When full, growth moves the
// elements in logical order into a fresh block starting at index 0 (head becomes 0).
// The state carries read/mut guard counts that block structural mutation
// (BorrowConflictError); element reads/writes are shallow aliases and never consult the
// guard. `Queue<T>` (`std.queue`) is the restricted FIFO interface over the same state.

public class DequeState<T> : IBorrowManaged where T: movable(T) {
private:
    T* data_ptr;
    isize cap;
    isize len;
    isize head;
    isize read_borrows;
    isize mut_borrows;

    private void __check_mutation() const {
        if read_borrows > 0 or mut_borrows > 0 { throw BorrowConflictError(); }
    }

    // Maps a logical index to its physical slot. Callers guarantee cap > 0 and
    // 0 <= logical <= cap, so head + logical < 2 * cap and one subtraction wraps.
    private isize __slot(isize logical) const {
        isize index = head + logical;
        if index >= cap { index -= cap; }
        return index;
    }

    // Shared borrow count for read cursors. Interior mutation keeps `items()` const.
    public void __acquire_read() const {
        if mut_borrows > 0 { throw BorrowConflictError(); }
        // SAFETY: interior borrow counter on a live state object.
        unsafe {
            isize* p = (&read_borrows) as isize*;
            *p += 1;
        }
    }

    public void __retain_read_copy() const {
        // SAFETY: interior borrow counter on a live state object.
        unsafe {
            isize* p = (&read_borrows) as isize*;
            *p += 1;
        }
    }

    public void __release_read() const {
        if read_borrows <= 0 { throw BorrowConflictError(); }
        // SAFETY: interior borrow counter on a live state object.
        unsafe {
            isize* p = (&read_borrows) as isize*;
            *p -= 1;
        }
    }

    public void __acquire_mut() const {
        if read_borrows > 0 or mut_borrows > 0 { throw BorrowConflictError(); }
        // SAFETY: interior borrow counter on a live state object.
        unsafe {
            isize* p = (&mut_borrows) as isize*;
            *p += 1;
        }
    }

    public void __retain_mut_copy() const {
        // SAFETY: interior borrow counter on a live state object.
        unsafe {
            isize* p = (&mut_borrows) as isize*;
            *p += 1;
        }
    }

    public void __release_mut() const {
        if mut_borrows <= 0 { throw BorrowConflictError(); }
        // SAFETY: interior borrow counter on a live state object.
        unsafe {
            isize* p = (&mut_borrows) as isize*;
            *p -= 1;
        }
    }

    private T* __alloc_block(isize capacity) {
        if capacity < 0 { throw OutOfMemoryError(); }
        if capacity == 0 { return null; }
        const isize maximum = 0x7FFFFFFFFFFFFFFF as isize;
        const isize element_size = sizeof(T) as isize;
        if element_size > 0 and capacity > maximum / element_size {
            throw OutOfMemoryError();
        }
        // SAFETY: raw object-layer slots; this state constructs elements and frees via __free_block.
        unsafe { return alloc_object_array<T>(capacity); }
    }

    private void __free_block(T* pointer, isize capacity) {
        // SAFETY: pointer came from alloc_object_array<T>(capacity) and is freed once.
        unsafe { free_object_array<T>(pointer, capacity); }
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

    // Moves the `len` live elements in logical order into a fresh block of `new_cap`
    // slots starting at index 0 (head becomes 0), then destroys the old slots and frees
    // the old block. On a throwing element move the fresh partial storage is cleaned up
    // and the old container remains valid (some elements may be moved-from).
    private void __reallocate(isize new_cap) {
        T* fresh = null;
        isize constructed = 0;
        try {
            fresh = __alloc_block(new_cap);
            while constructed < len {
                const isize slot = __slot(constructed);
                // SAFETY: constructed < len; old slot constructed, fresh has new_cap slots.
                unsafe { construct_at<T>(fresh + constructed, move *(data_ptr + slot)); }
                constructed += 1;
            }
        } catch (Error e) {
            // SAFETY: fresh holds `constructed` move-constructed elements.
            unsafe {
                isize i = 0;
                while i < constructed { destroy_at<T>(fresh + i); i += 1; }
            }
            __free_block(fresh, new_cap);
            throw;
        } catch (Exception e) {
            // SAFETY: fresh holds `constructed` move-constructed elements.
            unsafe {
                isize i = 0;
                while i < constructed { destroy_at<T>(fresh + i); i += 1; }
            }
            __free_block(fresh, new_cap);
            throw;
        }
        // SAFETY: all live elements moved into fresh; destroy every old slot.
        unsafe {
            isize i = 0;
            while i < len {
                const isize slot = __slot(i);
                destroy_at<T>(data_ptr + slot);
                i += 1;
            }
        }
        if data_ptr != null { __free_block(data_ptr, cap); }
        data_ptr = fresh;
        cap = new_cap;
        head = 0;
    }

    // Destroys the live elements and leaves the ring empty (storage is kept).
    private void __destroy_all() {
        // SAFETY: destroys each constructed logical slot in logical order.
        unsafe {
            isize i = 0;
            while i < len {
                const isize slot = __slot(i);
                destroy_at<T>(data_ptr + slot);
                i += 1;
            }
        }
        len = 0;
        head = 0;
    }

    private void __retain_impl(delegate (const ref T) => bool predicate) {
        const isize old_len = len;
        T* fresh = null;
        isize written = 0;
        try {
            fresh = __alloc_block(old_len);
            isize read_index = 0;
            while read_index < old_len {
                const isize slot = __slot(read_index);
                bool keep = false;
                // SAFETY: read_index < old_len; the slot is constructed.
                unsafe { keep = predicate(data_ptr[slot]); }
                if keep {
                    // SAFETY: fresh has old_len slots; written <= read_index < old_len.
                    unsafe { construct_at<T>(fresh + written, move *(data_ptr + slot)); }
                    written += 1;
                }
                read_index += 1;
            }
        } catch (Error e) {
            // SAFETY: cleans up the partially built fresh block; old slots stay valid.
            unsafe {
                isize j = 0;
                while j < written { destroy_at<T>(fresh + j); j += 1; }
            }
            __free_block(fresh, old_len);
            throw;
        } catch (Exception e) {
            // SAFETY: cleans up the partially built fresh block; old slots stay valid.
            unsafe {
                isize j = 0;
                while j < written { destroy_at<T>(fresh + j); j += 1; }
            }
            __free_block(fresh, old_len);
            throw;
        }
        // SAFETY: survivors moved into fresh; destroy every old slot.
        unsafe {
            isize j = 0;
            while j < old_len {
                const isize slot = __slot(j);
                destroy_at<T>(data_ptr + slot);
                j += 1;
            }
        }
        if data_ptr != null { __free_block(data_ptr, cap); }
        data_ptr = fresh;
        // Mirrors Vector.retain: capacity shrinks to the survivor count.
        cap = written;
        len = written;
        head = 0;
    }

public:
    public DequeState() {
        this.data_ptr = null;
        this.cap = 0;
        this.len = 0;
        this.head = 0;
        this.read_borrows = 0;
        this.mut_borrows = 0;
    }

    public DequeState(isize capacity) {
        this.data_ptr = null;
        this.cap = 0;
        this.len = 0;
        this.head = 0;
        this.read_borrows = 0;
        this.mut_borrows = 0;
        if capacity < 0 { throw InvalidOperationError(); }
        if capacity == 0 { return; }
        this.data_ptr = __alloc_block(capacity);
        this.cap = capacity;
    }

    public ~DequeState() {
        // SAFETY: destroys the constructed slots in logical order, then frees the block.
        unsafe {
            isize i = 0;
            while i < len {
                const isize slot = __slot(i);
                destroy_at<T>(data_ptr + slot);
                i += 1;
            }
        }
        if data_ptr != null { __free_block(data_ptr, cap); }
        data_ptr = null;
        cap = 0;
        len = 0;
        head = 0;
    }

    public isize length() const { return len; }
    public isize capacity() const { return cap; }
    public bool is_empty() const { return len == 0; }

    /// # Safety
    /// The caller must guarantee `0 <= index < length()` and no structural modification
    /// occurs while the returned pointer aliases the element storage; active protocol
    /// guards block structural edits on safe paths.
    public unsafe T* __raw_slot(isize index) const {
        // SAFETY: the caller upholds this method's contract.
        unsafe { return data_ptr + __slot(index); }
    }

    public const ref T __at(isize index) const {
        if index < 0 or index >= len { throw IndexError(); }
        // SAFETY: bounds checked above; the slot is constructed.
        unsafe { return data_ptr[__slot(index)]; }
    }

    public ref T __at_mut(isize index) {
        if index < 0 or index >= len { throw IndexError(); }
        // SAFETY: bounds checked above; the slot is constructed.
        unsafe { return data_ptr[__slot(index)]; }
    }

    public void reserve(isize additional) {
        __check_mutation();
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
        __check_mutation();
        if cap == len { return; }
        if len == 0 {
            if data_ptr != null { __free_block(data_ptr, cap); }
            data_ptr = null;
            cap = 0;
            head = 0;
            return;
        }
        __reallocate(len);
    }

    public void clear() {
        __check_mutation();
        __destroy_all();
    }

    public void truncate(isize new_length) {
        __check_mutation();
        if new_length < 0 { throw IndexError(); }
        if new_length >= len { return; }
        // SAFETY: destroys the logical tail slots [new_length, len).
        unsafe {
            isize i = new_length;
            while i < len {
                const isize slot = __slot(i);
                destroy_at<T>(data_ptr + slot);
                i += 1;
            }
        }
        len = new_length;
        if len == 0 { head = 0; }
    }

    public void push_back(T value) {
        __check_mutation();
        if len == cap {
            const isize maximum = 0x7FFFFFFFFFFFFFFF as isize;
            if len >= maximum { throw OutOfMemoryError(); }
            __reallocate(__grow_capacity(len + 1));
        }
        const isize slot = __slot(len);
        // SAFETY: len < cap and the mapped slot is uninitialized raw storage.
        unsafe { construct_at<T>(data_ptr + slot, move value); }
        len += 1;
    }

    public Option<T> pop_back() {
        __check_mutation();
        if len == 0 { return None; }
        const isize last = len - 1;
        const isize slot = __slot(last);
        // SAFETY: last < len; moves the element out of its constructed slot.
        Option<T> result = unsafe { Some(move *(data_ptr + slot)) };
        // SAFETY: the slot is moved-from; destroy it before shrinking the length.
        unsafe { destroy_at<T>(data_ptr + slot); }
        len = last;
        if len == 0 { head = 0; }
        return move result;
    }

    public void push_front(T value) {
        __check_mutation();
        if len == cap {
            const isize maximum = 0x7FFFFFFFFFFFFFFF as isize;
            if len >= maximum { throw OutOfMemoryError(); }
            __reallocate(__grow_capacity(len + 1));
        }
        isize slot = head - 1;
        if slot < 0 { slot = cap - 1; }
        // SAFETY: the slot before the front is uninitialized raw storage.
        unsafe { construct_at<T>(data_ptr + slot, move value); }
        head = slot;
        len += 1;
    }

    public Option<T> pop_front() {
        __check_mutation();
        if len == 0 { return None; }
        const isize slot = head;
        // SAFETY: head is the constructed front slot.
        Option<T> result = unsafe { Some(move *(data_ptr + slot)) };
        // SAFETY: the slot is moved-from; destroy it before advancing the head.
        unsafe { destroy_at<T>(data_ptr + slot); }
        isize next = head + 1;
        if next >= cap { next = 0; }
        head = next;
        len -= 1;
        if len == 0 { head = 0; }
        return move result;
    }

    public void insert_at(isize index, T value) {
        __check_mutation();
        if index < 0 or index > len { throw IndexError(); }
        if index == 0 { push_front(move value); return; }
        if index == len { push_back(move value); return; }
        if len == cap {
            const isize maximum = 0x7FFFFFFFFFFFFFFF as isize;
            if len >= maximum { throw OutOfMemoryError(); }
            __reallocate(__grow_capacity(len + 1));
        }
        const isize last_slot = __slot(len);
        // SAFETY: len < cap; slot at logical len is raw storage, slot len-1 constructed.
        unsafe {
            construct_at<T>(data_ptr + last_slot, move *(data_ptr + __slot(len - 1)));
        }
        isize i = len - 1;
        try {
            while i > index {
                // SAFETY: logical slots i and i-1 are constructed; shift right by move.
                unsafe { data_ptr[__slot(i)] = move data_ptr[__slot(i - 1)]; }
                i -= 1;
            }
            // SAFETY: the logical slot at index is constructed; move the new value into it.
            unsafe { data_ptr[__slot(index)] = move value; }
        } catch (Error e) {
            // SAFETY: the provisional slot at logical len was constructed; destroy it.
            unsafe { destroy_at<T>(data_ptr + last_slot); }
            throw;
        } catch (Exception e) {
            // SAFETY: the provisional slot at logical len was constructed; destroy it.
            unsafe { destroy_at<T>(data_ptr + last_slot); }
            throw;
        }
        len += 1;
    }

    public T remove_at(isize index) {
        __check_mutation();
        if index < 0 or index >= len { throw IndexError(); }
        if index == 0 { return pop_front().unwrap(); }
        if index == len - 1 { return pop_back().unwrap(); }
        const isize hole = __slot(index);
        // SAFETY: index < len; moves the element out of its constructed slot.
        T removed = unsafe { move *(data_ptr + hole) };
        isize i = index;
        while i + 1 < len {
            // SAFETY: logical slots i and i+1 are constructed; shift left by move.
            unsafe { data_ptr[__slot(i)] = move data_ptr[__slot(i + 1)]; }
            i += 1;
        }
        // SAFETY: the back slot is constructed (moved-from after the last shift).
        unsafe { destroy_at<T>(data_ptr + __slot(len - 1)); }
        len -= 1;
        return move removed;
    }

    public T swap_remove_at(isize index) {
        __check_mutation();
        if index < 0 or index >= len { throw IndexError(); }
        const isize slot = __slot(index);
        // SAFETY: index < len; moves the element out of its constructed slot.
        T removed = unsafe { move *(data_ptr + slot) };
        const isize last = len - 1;
        if index != last {
            const isize last_slot = __slot(last);
            // SAFETY: both slots are constructed; move the back element into the hole.
            unsafe { data_ptr[slot] = move *(data_ptr + last_slot); }
            // SAFETY: the back slot is moved-from; destroy it.
            unsafe { destroy_at<T>(data_ptr + last_slot); }
        } else {
            // SAFETY: the moved-from slot is still constructed; destroy it.
            unsafe { destroy_at<T>(data_ptr + slot); }
        }
        len = last;
        if len == 0 { head = 0; }
        return move removed;
    }

    public bool remove_value(T value) {
        __check_mutation();
        isize i = 0;
        while i < len {
            const isize slot = __slot(i);
            bool matched = false;
            // SAFETY: i < len and the slot is constructed.
            unsafe { matched = data_ptr[slot] == value; }
            if matched {
                T removed = remove_at(i);
                return true;
            }
            i += 1;
        }
        return false;
    }

    public void retain(delegate (const ref T) => bool predicate) {
        __check_mutation();
        if len == 0 { return; }
        // Hold a read guard while the predicate runs so structural edits attempted from
        // the callback are rejected instead of invalidating the in-progress migration.
        __acquire_read();
        try {
            __retain_impl(predicate);
        } catch (Error e) {
            __release_read();
            throw;
        } catch (Exception e) {
            __release_read();
            throw;
        }
        __release_read();
    }

    public DequeState<T> split_off(isize index) {
        __check_mutation();
        if index < 0 or index > len { throw IndexError(); }
        const isize tail = len - index;
        DequeState<T> result = new DequeState<T>();
        if tail > 0 {
            T* fresh = null;
            isize moved = 0;
            try {
                fresh = __alloc_block(tail);
                while moved < tail {
                    const isize slot = __slot(index + moved);
                    // SAFETY: index + moved < len; slot constructed, fresh has tail slots.
                    unsafe { construct_at<T>(fresh + moved, move *(data_ptr + slot)); }
                    moved += 1;
                }
            } catch (Error e) {
                // SAFETY: fresh holds `moved` move-constructed elements.
                unsafe {
                    isize i = 0;
                    while i < moved { destroy_at<T>(fresh + i); i += 1; }
                }
                __free_block(fresh, tail);
                throw;
            } catch (Exception e) {
                // SAFETY: fresh holds `moved` move-constructed elements.
                unsafe {
                    isize i = 0;
                    while i < moved { destroy_at<T>(fresh + i); i += 1; }
                }
                __free_block(fresh, tail);
                throw;
            }
            result.data_ptr = fresh;
            result.cap = tail;
            result.len = tail;
            result.head = 0;
        }
        // SAFETY: destroys the moved-from tail slots of this deque.
        unsafe {
            isize j = index;
            while j < len {
                const isize slot = __slot(j);
                destroy_at<T>(data_ptr + slot);
                j += 1;
            }
        }
        len = index;
        if len == 0 { head = 0; }
        return move result;
    }

    public DequeState<T> clone() const where T: copyable(T) {
        DequeState<T> result = new DequeState<T>(len);
        isize i = 0;
        while i < len {
            const isize slot = __slot(i);
            // SAFETY: result has len raw slots; copies the constructed slot.
            unsafe { construct_at<T>(result.data_ptr + i, data_ptr[slot]); }
            result.len = i + 1;
            i += 1;
        }
        return move result;
    }

    public T[] to_array() const where T: copyable(T) & (has_default(T) | is_reference(T)) {
        T[] result = new T[len];
        isize i = 0;
        while i < len {
            const isize slot = __slot(i);
            // SAFETY: i < len; the slot is constructed and result[i] is in bounds.
            unsafe { result[i] = data_ptr[slot]; }
            i += 1;
        }
        return move result;
    }

    public Option<T> first() const where T: copyable(T) {
        if len == 0 { return None; }
        // SAFETY: the front slot at head is constructed.
        unsafe { return Some(data_ptr[head]); }
    }

    public Option<T> last() const where T: copyable(T) {
        if len == 0 { return None; }
        // SAFETY: the back slot is constructed.
        unsafe { return Some(data_ptr[__slot(len - 1)]); }
    }

    public Option<isize> index_of(T value) const {
        isize i = 0;
        while i < len {
            const isize slot = __slot(i);
            bool matched = false;
            // SAFETY: i < len and the slot is constructed.
            unsafe { matched = data_ptr[slot] == value; }
            if matched { return Some(i); }
            i += 1;
        }
        return None;
    }

    public Option<isize> last_index_of(T value) const {
        isize i = len - 1;
        while i >= 0 {
            const isize slot = __slot(i);
            bool matched = false;
            // SAFETY: 0 <= i < len and the slot is constructed.
            unsafe { matched = data_ptr[slot] == value; }
            if matched { return Some(i); }
            i -= 1;
        }
        return None;
    }

    public bool contains(T value) const {
        isize i = 0;
        while i < len {
            const isize slot = __slot(i);
            bool matched = false;
            // SAFETY: i < len and the slot is constructed.
            unsafe { matched = data_ptr[slot] == value; }
            if matched { return true; }
            i += 1;
        }
        return false;
    }

    public Option<T> find(delegate (const ref T) => bool predicate) const where T: copyable(T) {
        const bool held = read_borrows > 0 or mut_borrows > 0;
        if not held { __acquire_read(); }
        Option<T> matched = None;
        try {
            isize i = 0;
            while i < len {
                const isize slot = __slot(i);
                bool keep = false;
                // SAFETY: i < len and the slot is constructed.
                unsafe { keep = predicate(data_ptr[slot]); }
                if keep {
                    // SAFETY: i < len; copies the matched element out.
                    unsafe { matched = Some(data_ptr[slot]); }
                    i = len;
                } else {
                    i += 1;
                }
            }
        } catch (Error e) {
            if not held { __release_read(); }
            throw;
        } catch (Exception e) {
            if not held { __release_read(); }
            throw;
        }
        if not held { __release_read(); }
        return move matched;
    }
}

// Scoped reference guard for Deque. Construction acquires a read or write guard on
// DequeState; destruction releases it. Copying keeps the same mode and increments the
// state count; move transfers the guard.
public struct DequeBorrowGuard<T> where T: movable(T) {
private:
    DequeState<T> state;
    bool write;

public:
    public DequeBorrowGuard(DequeState<T> state_value, bool write_value) {
        if write_value { state_value.__acquire_mut(); }
        else { state_value.__acquire_read(); }
        this.state = move state_value;
        this.write = write_value;
    }

    public DequeBorrowGuard(const ref DequeBorrowGuard<T> other) {
        state = other.state;
        write = other.write;
        if state != null {
            if write { state.__retain_mut_copy(); }
            else { state.__retain_read_copy(); }
        }
    }

    public DequeBorrowGuard(move DequeBorrowGuard<T> other) {
        state = other.state;
        write = other.write;
        other.state = null;
        other.write = false;
    }

    public void operator=(const ref DequeBorrowGuard<T> other) {
        if state != null {
            if write { state.__release_mut(); }
            else { state.__release_read(); }
        }
        state = other.state;
        write = other.write;
        if state != null {
            if write { state.__retain_mut_copy(); }
            else { state.__retain_read_copy(); }
        }
    }

    public void operator=(move DequeBorrowGuard<T> other) {
        if state != null {
            if write { state.__release_mut(); }
            else { state.__release_read(); }
        }
        state = other.state;
        write = other.write;
        other.state = null;
        other.write = false;
    }

    public ~DequeBorrowGuard() {
        if state != null {
            if write { state.__release_mut(); }
            else { state.__release_read(); }
        }
    }
}

// Read-only borrowed deque cursor in logical order (front to back). Copying a cursor
// copies its position and retains the shared read guard; moving transfers the cursor and
// its guard. It holds the DequeState handle and a guard field so derived copy/move/drop
// maintain the guard count.
public struct DequeItemsCursor<T> : IConstRefCursor<T> where T: movable(T) {
private:
    DequeState<T> state;
    DequeBorrowGuard<T> guard;
    isize count;
    isize yielded;
    T* cur_ptr;

public:
    public DequeItemsCursor(DequeState<T> state, isize count) {
        this.state = state;
        this.count = count;
        this.yielded = 0;
        this.cur_ptr = null;
        if this.state != null {
            if count < 0 or count > this.state.length() { throw IndexError(); }
            this.guard = DequeBorrowGuard<T>(state, false);
        }
    }

    public bool next() {
        if state == null or yielded >= count { return false; }
        yielded += 1;
        // SAFETY: yielded <= count <= length and the read guard blocks layout changes.
        unsafe { cur_ptr = state.__raw_slot(yielded - 1); }
        return true;
    }

    public const ref T current() {
        if yielded <= 0 or yielded > count or cur_ptr == null { throw IndexError(); }
        // SAFETY: cur_ptr was set by next() to a live element slot.
        unsafe { return cur_ptr[0]; }
    }
}

// Mutable borrowed deque cursor in logical order.
public struct DequeItemsMutCursor<T> : IRefCursor<T> where T: movable(T) {
private:
    DequeState<T> state;
    DequeBorrowGuard<T> guard;
    isize count;
    isize yielded;
    T* cur_ptr;

public:
    public DequeItemsMutCursor(DequeState<T> state, isize count) {
        this.state = state;
        this.count = count;
        this.yielded = 0;
        this.cur_ptr = null;
        if this.state != null {
            if count < 0 or count > this.state.length() { throw IndexError(); }
            this.guard = DequeBorrowGuard<T>(state, true);
        }
    }

    public bool next() {
        if state == null or yielded >= count { return false; }
        yielded += 1;
        // SAFETY: yielded <= count <= length and the exclusive guard blocks layout changes.
        unsafe { cur_ptr = state.__raw_slot(yielded - 1); }
        return true;
    }

    public ref T current() {
        if yielded <= 0 or yielded > count or cur_ptr == null { throw IndexError(); }
        // SAFETY: cur_ptr was set by next() to a live element slot.
        unsafe { return cur_ptr[0]; }
    }
}

public class Deque<T> : IBorrowGuarded<DequeBorrowGuard<T>> where T: movable(T) {
private:
    DequeState<T> state;

    private Deque(DequeState<T> state_value) {
        this.state = move state_value;
    }

public:
    public DequeBorrowGuard<T> acquire_read() const {
        return DequeBorrowGuard<T>(state, false);
    }

    public DequeBorrowGuard<T> acquire_write() {
        return DequeBorrowGuard<T>(state, true);
    }

    public Deque() {
        this.state = new DequeState<T>();
    }

    // Copies the elements in iteration order: the first element becomes the front.
    public implicit Deque(Elements<T> xs) where T: copyable(T) {
        this.state = new DequeState<T>();
        const isize count = xs.length();
        this.state.reserve(count);
        for x in xs {
            this.state.push_back(x);
        }
    }

    public static Deque<T> with_capacity(isize capacity) {
        if capacity < 0 { throw InvalidOperationError(); }
        DequeState<T> st = new DequeState<T>(capacity);
        Deque<T> result = new Deque<T>(move st);
        return move result;
    }

    public isize length() const { return state.length(); }
    public isize capacity() const { return state.capacity(); }
    public bool is_empty() const { return state.is_empty(); }

    public void reserve(isize additional) { state.reserve(additional); }
    public bool try_reserve(isize additional) { return state.try_reserve(additional); }
    public void shrink_to_fit() { state.shrink_to_fit(); }
    public void clear() { state.clear(); }
    public void truncate(isize new_length) { state.truncate(new_length); }

    public void push_back(T value) { state.push_back(move value); }
    public Option<T> pop_back() { return state.pop_back(); }
    public void push_front(T value) { state.push_front(move value); }
    public Option<T> pop_front() { return state.pop_front(); }

    public void insert_at(isize index, T value) {
        state.insert_at(index, move value);
    }
    public T remove_at(isize index) { return state.remove_at(index); }
    public T swap_remove_at(isize index) { return state.swap_remove_at(index); }
    public bool remove_value(T value) { return state.remove_value(move value); }
    public void retain(delegate (const ref T) => bool predicate) {
        state.retain(predicate);
    }

    public Deque<T> split_off(isize index) {
        DequeState<T> tail = state.split_off(index);
        return new Deque<T>(move tail);
    }

    public ref T operator[](isize index) {
        if index < 0 or index >= state.length() { throw IndexError(); }
        return state.__at_mut(index);
    }

    public const ref T operator[](isize index) const {
        if index < 0 or index >= state.length() { throw IndexError(); }
        return state.__at(index);
    }

    /// # Safety
    /// The caller must guarantee `0 <= index < length()`.
    public unsafe ref T at(isize index) {
        // SAFETY: the caller guarantees the index is in bounds.
        return state.__at_mut(index);
    }

    public Deque<T> clone() const where T: copyable(T) {
        DequeState<T> copied = state.clone();
        return new Deque<T>(move copied);
    }

    public T[] to_array() const where T: copyable(T) & (has_default(T) | is_reference(T)) {
        return state.to_array();
    }
    public Option<T> first() const where T: copyable(T) { return state.first(); }
    public Option<T> last() const where T: copyable(T) { return state.last(); }
    public Option<isize> index_of(T value) const { return state.index_of(move value); }
    public Option<isize> last_index_of(T value) const {
        return state.last_index_of(move value);
    }
    public bool contains(T value) const { return state.contains(move value); }
    public Option<T> find(delegate (const ref T) => bool predicate) const where T: copyable(T) {
        return state.find(predicate);
    }

    // Read-only borrowed item cursor in logical order (front to back); holds a shared guard.
    public DequeItemsCursor<T> items() const {
        const isize count = state.length();
        return DequeItemsCursor<T>(state, count);
    }

    // Mutable borrowed item cursor in logical order; exclusive against other cursors and
    // structural edits.
    public DequeItemsMutCursor<T> items_mut() {
        const isize count = state.length();
        return DequeItemsMutCursor<T>(state, count);
    }
}
