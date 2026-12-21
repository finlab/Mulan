// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.mem;
use std.cursors;
use std.borrow;

// std.vector — contiguous growable sequence, class handle semantics.
//
// `Vector<T>` is a class: copying a handle retains it and shares the same elements;
// `clone()` makes an independent copy. Elements live in a separate `VectorState<T>`
// object shared with item cursors, so cursors keep the storage alive. The state carries
// read/mut guard counts that block structural mutation (BorrowConflictError); element
// reads/writes are shallow aliases and never consult the guard.

public class VectorState<T> : IBorrowManaged where T: movable(T) & (is_value(T) | is_reference(T)) {
private:
    isize read_borrows;
    isize mut_borrows;
    T* data_ptr;
    isize len;
    isize cap;

    private void __check_mutation() const {
        if read_borrows > 0 or mut_borrows > 0 { throw BorrowConflictError(); }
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

    // Moves the first `len` elements into fresh storage of `new_cap` slots and frees the
    // old buffer. On a throwing element move, the fresh partial storage is cleaned up and
    // the old container remains valid (some elements may be moved-from).
    private void __reallocate(isize new_cap) {
        T* fresh = null;
        isize constructed = 0;
        try {
            // SAFETY: new_cap > 0 raw storage; caller checks overflow.
            unsafe { fresh = alloc_object_array<T>(new_cap); }
            if fresh == null { throw OutOfMemoryError(); }
            while constructed < len {
                // SAFETY: constructed < len <= new_cap; source slot is constructed.
                unsafe {
                    construct_at<T>(fresh + constructed, move *(data_ptr + constructed));
                }
                constructed += 1;
            }
        } catch (Error e) {
            // SAFETY: fresh holds `constructed` move-constructed elements.
            unsafe {
                isize i = 0;
                while i < constructed { destroy_at<T>(fresh + i); i += 1; }
                if fresh != null { free_object_array<T>(fresh, new_cap); }
            }
            throw;
        } catch (Exception e) {
            // SAFETY: fresh holds `constructed` move-constructed elements.
            unsafe {
                isize i = 0;
                while i < constructed { destroy_at<T>(fresh + i); i += 1; }
                if fresh != null { free_object_array<T>(fresh, new_cap); }
            }
            throw;
        }
        // SAFETY: all live elements moved into fresh; release the moved-from old slots.
        unsafe {
            isize i = 0;
            while i < len { destroy_at<T>(data_ptr + i); i += 1; }
            free_object_array<T>(data_ptr, cap);
            data_ptr = fresh;
            cap = new_cap;
        }
    }

public:
    public VectorState() {
        data_ptr = null;
        len = 0;
        cap = 0;
        read_borrows = 0;
        mut_borrows = 0;
    }

    public VectorState(isize capacity) {
        data_ptr = null;
        len = 0;
        cap = 0;
        read_borrows = 0;
        mut_borrows = 0;
        if capacity < 0 { throw InvalidOperationError(); }
        if capacity > 0 {
            const isize maximum = 0x7FFFFFFFFFFFFFFF as isize;
            const isize element_size = sizeof(T) as isize;
            if element_size > 0 and capacity > maximum / element_size {
                throw OutOfMemoryError();
            }
            // SAFETY: raw storage for capacity unconstructed slots.
            unsafe { data_ptr = alloc_object_array<T>(capacity); }
            cap = capacity;
        }
    }

    public ~VectorState() {
        // SAFETY: data_ptr owns `len` constructed elements in `cap` slots.
        unsafe {
            isize i = 0;
            while i < len { destroy_at<T>(data_ptr + i); i += 1; }
            free_object_array<T>(data_ptr, cap);
        }
    }

    public isize length() const { return len; }
    public isize capacity() const { return cap; }
    public bool is_empty() const { return len == 0; }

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
    /// occurs while the returned pointer aliases the element storage; active protocol
    /// guards block structural edits on safe paths.
    public unsafe T* __raw_data() const {
        return data_ptr;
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
            // SAFETY: releases the empty buffer owned by this state.
            unsafe { free_object_array<T>(data_ptr, cap); }
            data_ptr = null;
            cap = 0;
            return;
        }
        __reallocate(len);
    }

    public void clear() {
        __check_mutation();
        // SAFETY: destroys each constructed slot; capacity storage is kept.
        unsafe {
            isize i = 0;
            while i < len { destroy_at<T>(data_ptr + i); i += 1; }
        }
        len = 0;
    }

    public void truncate(isize new_length) {
        __check_mutation();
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
        __check_mutation();
        if len == cap {
            const isize maximum = 0x7FFFFFFFFFFFFFFF as isize;
            if len >= maximum { throw OutOfMemoryError(); }
            __reallocate(__grow_capacity(len + 1));
        }
        // SAFETY: len < cap and slot len is uninitialized raw storage.
        unsafe { construct_at<T>(data_ptr + len, move value); }
        len += 1;
    }

    public Option<T> pop_back() {
        __check_mutation();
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
        __check_mutation();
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
        __check_mutation();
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
        __check_mutation();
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

    public bool remove_value(T value) {
        __check_mutation();
        isize i = 0;
        while i < len {
            bool equal = false;
            // SAFETY: i < len; slot is constructed.
            unsafe { equal = data_ptr[i] == value; }
            if equal {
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
        const isize old_len = len;
        T* fresh = null;
        isize written = 0;
        isize read_index = 0;
        try {
            // SAFETY: raw storage for at most old_len survivors.
            unsafe { fresh = alloc_object_array<T>(old_len); }
            if fresh == null { throw OutOfMemoryError(); }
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
                if fresh != null { free_object_array<T>(fresh, old_len); }
            }
            __release_read();
            throw;
        } catch (Exception e) {
            // SAFETY: cleans up the partially built fresh buffer; old slots stay valid.
            unsafe {
                isize j = 0;
                while j < written { destroy_at<T>(fresh + j); j += 1; }
                if fresh != null { free_object_array<T>(fresh, old_len); }
            }
            __release_read();
            throw;
        }
        // SAFETY: survivors were moved into fresh; destroy every old slot and free old.
        unsafe {
            isize j = 0;
            while j < old_len { destroy_at<T>(data_ptr + j); j += 1; }
            free_object_array<T>(data_ptr, cap);
            data_ptr = fresh;
            len = written;
            cap = written;
        }
        __release_read();
    }

    public VectorState<T> split_off(isize index) {
        __check_mutation();
        if index < 0 or index > len { throw IndexError(); }
        const isize tail = len - index;
        VectorState<T> result = new VectorState<T>(tail);
        isize i = 0;
        while i < tail {
            // SAFETY: source slot index+i is constructed; result has tail raw slots.
            unsafe {
                construct_at<T>(result.data_ptr + i, move *(data_ptr + index + i));
            }
            result.len = i + 1;
            i += 1;
        }
        // SAFETY: destroys the moved-from tail slots of this state.
        unsafe {
            isize j = index;
            while j < len { destroy_at<T>(data_ptr + j); j += 1; }
        }
        len = index;
        return move result;
    }

    public VectorState<T> clone() const where T: copyable(T) {
        VectorState<T> copy = new VectorState<T>(len);
        isize i = 0;
        while i < len {
            // SAFETY: copy has len raw slots; copies slot i.
            unsafe { construct_at<T>(copy.data_ptr + i, data_ptr[i]); }
            copy.len = i + 1;
            i += 1;
        }
        return move copy;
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

    public Option<isize> index_of(T value) const {
        isize i = 0;
        while i < len {
            bool equal = false;
            // SAFETY: i < len; slot is constructed.
            unsafe { equal = data_ptr[i] == value; }
            if equal { return Some(i); }
            i += 1;
        }
        return None;
    }

    public Option<isize> last_index_of(T value) const {
        isize i = len - 1;
        while i >= 0 {
            bool equal = false;
            // SAFETY: i < len; slot is constructed.
            unsafe { equal = data_ptr[i] == value; }
            if equal { return Some(i); }
            i -= 1;
        }
        return None;
    }

    public bool contains(T value) const {
        isize i = 0;
        while i < len {
            bool equal = false;
            // SAFETY: i < len; slot is constructed.
            unsafe { equal = data_ptr[i] == value; }
            if equal { return true; }
            i += 1;
        }
        return false;
    }

    public Option<T> find(delegate (const ref T) => bool predicate) const where T: copyable(T) {
        // Hold a read guard while the predicate runs so structural edits attempted from
        // the callback are rejected; if a guard is already active it already blocks them.
        const bool held = read_borrows > 0 or mut_borrows > 0;
        if not held { __acquire_read(); }
        isize i = 0;
        try {
            while i < len {
                bool keep = false;
                // SAFETY: i < len; slot is constructed.
                unsafe { keep = predicate(data_ptr[i]); }
                if keep {
                    // SAFETY: i < len; copies the matched element out.
                    unsafe {
                        Option<T> matched = Some(data_ptr[i]);
                        if not held { __release_read(); }
                        return move matched;
                    }
                }
                i += 1;
            }
        } catch (Error e) {
            if not held { __release_read(); }
            throw;
        } catch (Exception e) {
            if not held { __release_read(); }
            throw;
        }
        if not held { __release_read(); }
        return None;
    }
}

// Read-only borrowed item cursor. Copying a cursor keeps both positions and retains the
// shared borrow count; moving transfers the cursor and its guard.
public struct VectorItemsCursor<T> : IConstRefCursor<T> where T: movable(T) & (is_value(T) | is_reference(T)) {
private:
    VectorState<T> state;
    isize index;
    isize end;
    T* cur_ptr;

public:
    public VectorItemsCursor(VectorState<T> state, isize start, isize end) {
        this.state = move state;
        this.index = start;
        this.end = end;
        this.cur_ptr = null;
        if this.state != null {
            if start < 0 or end < start or end > this.state.length() {
                throw IndexError();
            }
            this.state.__acquire_read();
        }
    }

    public VectorItemsCursor(const ref VectorItemsCursor<T> other) {
        state = other.state;
        index = other.index;
        end = other.end;
        cur_ptr = other.cur_ptr;
        if state != null { state.__retain_read_copy(); }
    }

    public VectorItemsCursor(move VectorItemsCursor<T> other) {
        state = other.state;
        index = other.index;
        end = other.end;
        cur_ptr = other.cur_ptr;
        other.state = null;
        other.index = 0;
        other.end = 0;
        other.cur_ptr = null;
    }

    public void operator=(const ref VectorItemsCursor<T> other) {
        if state == other.state {
            index = other.index;
            end = other.end;
            cur_ptr = other.cur_ptr;
            return;
        }
        if state != null { state.__release_read(); }
        state = other.state;
        index = other.index;
        end = other.end;
        cur_ptr = other.cur_ptr;
        if state != null { state.__retain_read_copy(); }
    }

    public void operator=(move VectorItemsCursor<T> other) {
        if state == other.state {
            index = other.index;
            end = other.end;
            cur_ptr = other.cur_ptr;
            return;
        }
        if state != null { state.__release_read(); }
        state = other.state;
        index = other.index;
        end = other.end;
        cur_ptr = other.cur_ptr;
        other.state = null;
        other.index = 0;
        other.end = 0;
        other.cur_ptr = null;
    }

    public ~VectorItemsCursor() {
        if state != null { state.__release_read(); }
    }

    public bool next() {
        if index >= end or state == null { return false; }
        index += 1;
        // SAFETY: index-1 is within the validated range and the read guard blocks reallocation.
        unsafe { cur_ptr = state.__raw_data() + (index - 1); }
        return true;
    }

    public const ref T current() {
        if index <= 0 or index > end or cur_ptr == null { throw IndexError(); }
        // SAFETY: cur_ptr was set by next() to a live element slot.
        unsafe { return cur_ptr[0]; }
    }
}

// Mutable borrowed item cursor.
public struct VectorItemsMutCursor<T> : IRefCursor<T> where T: movable(T) & (is_value(T) | is_reference(T)) {
private:
    VectorState<T> state;
    isize index;
    isize end;
    T* cur_ptr;

public:
    public VectorItemsMutCursor(VectorState<T> state, isize start, isize end) {
        this.state = move state;
        this.index = start;
        this.end = end;
        this.cur_ptr = null;
        if this.state != null {
            if start < 0 or end < start or end > this.state.length() {
                throw IndexError();
            }
            this.state.__acquire_mut();
        }
    }

    public VectorItemsMutCursor(const ref VectorItemsMutCursor<T> other) {
        state = other.state;
        index = other.index;
        end = other.end;
        cur_ptr = other.cur_ptr;
        if state != null { state.__retain_mut_copy(); }
    }

    public VectorItemsMutCursor(move VectorItemsMutCursor<T> other) {
        state = other.state;
        index = other.index;
        end = other.end;
        cur_ptr = other.cur_ptr;
        other.state = null;
        other.index = 0;
        other.end = 0;
        other.cur_ptr = null;
    }

    public void operator=(const ref VectorItemsMutCursor<T> other) {
        if state == other.state {
            index = other.index;
            end = other.end;
            cur_ptr = other.cur_ptr;
            return;
        }
        if state != null { state.__release_mut(); }
        state = other.state;
        index = other.index;
        end = other.end;
        cur_ptr = other.cur_ptr;
        if state != null { state.__retain_mut_copy(); }
    }

    public void operator=(move VectorItemsMutCursor<T> other) {
        if state == other.state {
            index = other.index;
            end = other.end;
            cur_ptr = other.cur_ptr;
            return;
        }
        if state != null { state.__release_mut(); }
        state = other.state;
        index = other.index;
        end = other.end;
        cur_ptr = other.cur_ptr;
        other.state = null;
        other.index = 0;
        other.end = 0;
        other.cur_ptr = null;
    }

    public ~VectorItemsMutCursor() {
        if state != null { state.__release_mut(); }
    }

    public bool next() {
        if index >= end or state == null { return false; }
        index += 1;
        // SAFETY: index-1 is within the validated range and the exclusive guard blocks reallocation.
        unsafe { cur_ptr = state.__raw_data() + (index - 1); }
        return true;
    }

    public ref T current() {
        if index <= 0 or index > end or cur_ptr == null { throw IndexError(); }
        // SAFETY: cur_ptr was set by next() to a live element slot.
        unsafe { return cur_ptr[0]; }
    }
}

// Scoped reference guard for Vector. Construction acquires a read or write guard on
// VectorState; destruction releases it. Copying keeps the same mode and increments the
// state count; move transfers the guard.
public struct VectorBorrowGuard<T> where T: movable(T) & (is_value(T) | is_reference(T)) {
private:
    VectorState<T> state;
    bool write;

public:
    public VectorBorrowGuard(VectorState<T> state_value, bool write_value) {
        if write_value { state_value.__acquire_mut(); }
        else { state_value.__acquire_read(); }
        this.state = move state_value;
        this.write = write_value;
    }

    public VectorBorrowGuard(const ref VectorBorrowGuard<T> other) {
        state = other.state;
        write = other.write;
        if state != null {
            if write { state.__retain_mut_copy(); }
            else { state.__retain_read_copy(); }
        }
    }

    public VectorBorrowGuard(move VectorBorrowGuard<T> other) {
        state = other.state;
        write = other.write;
        other.state = null;
        other.write = false;
    }

    public void operator=(const ref VectorBorrowGuard<T> other) {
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

    public void operator=(move VectorBorrowGuard<T> other) {
        if state != null {
            if write { state.__release_mut(); }
            else { state.__release_read(); }
        }
        state = other.state;
        write = other.write;
        other.state = null;
        other.write = false;
    }

    public ~VectorBorrowGuard() {
        if state != null {
            if write { state.__release_mut(); }
            else { state.__release_read(); }
        }
    }
}

public class Vector<T> : IBorrowGuarded<VectorBorrowGuard<T>> where T: movable(T) & (is_value(T) | is_reference(T)) {
private:
    VectorState<T> state;

    private Vector(VectorState<T> state_value) {
        this.state = move state_value;
    }

public:
    public VectorBorrowGuard<T> acquire_read() const {
        return VectorBorrowGuard<T>(state, false);
    }

    public VectorBorrowGuard<T> acquire_write() {
        return VectorBorrowGuard<T>(state, true);
    }

    public Vector() {
        this.state = new VectorState<T>();
    }

    public implicit Vector(Elements<T> xs) {
        this.state = new VectorState<T>();
        const isize count = xs.length();
        this.state.reserve(count);
        for x in xs {
            this.state.push_back(x);
        }
    }

    public static Vector<T> with_capacity(isize capacity) {
        if capacity < 0 { throw InvalidOperationError(); }
        VectorState<T> st = new VectorState<T>(capacity);
        Vector<T> result = new Vector<T>(move st);
        return move result;
    }

    public isize length() const { return state.length(); }
    public isize capacity() const { return state.capacity(); }
    public bool is_empty() const { return state.length() == 0; }

    public void reserve(isize additional) { state.reserve(additional); }
    public bool try_reserve(isize additional) { return state.try_reserve(additional); }
    public void shrink_to_fit() { state.shrink_to_fit(); }
    public void clear() { state.clear(); }
    public void truncate(isize new_length) { state.truncate(new_length); }

    public void push_back(T value) { state.push_back(move value); }
    public Option<T> pop_back() { return state.pop_back(); }
    public void insert_at(isize index, T value) {
        state.insert_at(index, move value);
    }
    public T remove_at(isize index) { return state.remove_at(index); }
    public T swap_remove_at(isize index) { return state.swap_remove_at(index); }
    public bool remove_value(T value) { return state.remove_value(move value); }
    public void retain(delegate (const ref T) => bool predicate) {
        state.retain(predicate);
    }

    public Vector<T> split_off(isize index) {
        VectorState<T> tail = state.split_off(index);
        return new Vector<T>(move tail);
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

    public Vector<T> clone() const where T: copyable(T) {
        VectorState<T> copied = state.clone();
        return new Vector<T>(move copied);
    }

    public T[] to_array() const where T: copyable(T) & (has_default(T) | is_reference(T)) { return state.to_array(); }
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

    // Read-only borrowed item cursor; holds a shared guard on the state (layout safety).
    public VectorItemsCursor<T> items() const {
        const isize count = state.length();
        return VectorItemsCursor<T>(state, 0, count);
    }

    // Mutable borrowed item cursor; exclusive against other cursors and structural edits.
    public VectorItemsMutCursor<T> items_mut() {
        const isize count = state.length();
        return VectorItemsMutCursor<T>(state, 0, count);
    }
}
