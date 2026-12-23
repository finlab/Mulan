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

public class VectorState<T> : IBorrowManaged where T: movable(T) {
private:
    GrowableBuffer<T> storage;
    isize read_borrows;
    isize mut_borrows;

    private void __check_mutation() const {
        if read_borrows > 0 or mut_borrows > 0 { throw BorrowConflictError(); }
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

    public const ref T __at(isize index) const {
        return storage.__at(index);
    }

    public ref T __at_mut(isize index) {
        return storage.__at_mut(index);
    }

    /// # Safety
    /// The caller must guarantee the index is in bounds and no structural modification
    /// occurs while the returned pointer aliases the element storage; active protocol
    /// guards block structural edits on safe paths.
    public unsafe T* __raw_data() const {
        // SAFETY: the caller upholds this method's contract; delegates to the storage.
        unsafe { return storage.__raw_data(); }
    }

public:
    public VectorState() {
        this.storage = GrowableBuffer<T>();
        this.read_borrows = 0;
        this.mut_borrows = 0;
    }

    public VectorState(isize capacity) {
        this.storage = GrowableBuffer<T>(capacity);
        this.read_borrows = 0;
        this.mut_borrows = 0;
    }

    public isize length() const { return storage.length(); }
    public isize capacity() const { return storage.capacity(); }
    public bool is_empty() const { return storage.length() == 0; }

    public void reserve(isize additional) {
        __check_mutation();
        storage.reserve(additional);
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
        storage.shrink_to_fit();
    }

    public void clear() {
        __check_mutation();
        storage.clear();
    }

    public void truncate(isize new_length) {
        __check_mutation();
        storage.truncate(new_length);
    }

    public void push_back(T value) {
        __check_mutation();
        storage.push_back(move value);
    }

    public Option<T> pop_back() {
        __check_mutation();
        return storage.pop_back();
    }

    public void insert_at(isize index, T value) {
        __check_mutation();
        storage.insert_at(index, move value);
    }

    public T remove_at(isize index) {
        __check_mutation();
        return storage.remove_at(index);
    }

    public T swap_remove_at(isize index) {
        __check_mutation();
        return storage.swap_remove_at(index);
    }

    public bool remove_value(T value) {
        __check_mutation();
        const isize count = storage.length();
        // SAFETY: count elements are constructed in the storage block.
        unsafe {
            T* data = storage.__raw_data();
            isize i = 0;
            while i < count {
                if data[i] == value {
                    T removed = storage.remove_at(i);
                    return true;
                }
                i += 1;
            }
        }
        return false;
    }

    public void retain(delegate (const ref T) => bool predicate) {
        __check_mutation();
        if storage.length() == 0 { return; }
        // Hold a read guard while the predicate runs so structural edits attempted from
        // the callback are rejected instead of invalidating the in-progress migration.
        __acquire_read();
        try {
            storage.retain(predicate);
        } catch (Error e) {
            __release_read();
            throw;
        } catch (Exception e) {
            __release_read();
            throw;
        }
        __release_read();
    }

    public VectorState<T> split_off(isize index) {
        __check_mutation();
        GrowableBuffer<T> tail = storage.split_off(index);
        VectorState<T> result = new VectorState<T>();
        result.storage = move tail;
        return move result;
    }

    public VectorState<T> clone() const where T: copyable(T) {
        GrowableBuffer<T> copied = storage.clone();
        VectorState<T> result = new VectorState<T>();
        result.storage = move copied;
        return move result;
    }

    public T[] to_array() const where T: copyable(T) & (has_default(T) | is_reference(T)) {
        return storage.to_array();
    }

    public Option<T> first() const where T: copyable(T) { return storage.first(); }
    public Option<T> last() const where T: copyable(T) { return storage.last(); }

    public Option<isize> index_of(T value) const {
        const isize count = storage.length();
        // SAFETY: count elements are constructed in the storage block.
        unsafe {
            T* data = storage.__raw_data();
            isize i = 0;
            while i < count {
                if data[i] == value { return Some(i); }
                i += 1;
            }
        }
        return None;
    }

    public Option<isize> last_index_of(T value) const {
        const isize count = storage.length();
        // SAFETY: count elements are constructed in the storage block.
        unsafe {
            T* data = storage.__raw_data();
            isize i = count - 1;
            while i >= 0 {
                if data[i] == value { return Some(i); }
                i -= 1;
            }
        }
        return None;
    }

    public bool contains(T value) const {
        const isize count = storage.length();
        // SAFETY: count elements are constructed in the storage block.
        unsafe {
            T* data = storage.__raw_data();
            isize i = 0;
            while i < count {
                if data[i] == value { return true; }
                i += 1;
            }
        }
        return false;
    }

    public Option<T> find(delegate (const ref T) => bool predicate) const where T: copyable(T) {
        // Hold a read guard while the predicate runs so structural edits attempted from
        // the callback are rejected; if a guard is already active it already blocks them.
        const bool held = read_borrows > 0 or mut_borrows > 0;
        if not held { __acquire_read(); }
        try {
            Option<T> matched = storage.find(predicate);
            if not held { __release_read(); }
            return move matched;
        } catch (Error e) {
            if not held { __release_read(); }
            throw;
        } catch (Exception e) {
            if not held { __release_read(); }
            throw;
        }
    }
}

// Read-only borrowed item cursor. Copying a cursor keeps both positions and retains the
// shared borrow count; moving transfers the cursor and its guard.
public struct VectorItemsCursor<T> : IConstRefCursor<T> where T: movable(T) {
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
public struct VectorItemsMutCursor<T> : IRefCursor<T> where T: movable(T) {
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
public struct VectorBorrowGuard<T> where T: movable(T) {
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

public class Vector<T> : IBorrowGuarded<VectorBorrowGuard<T>> where T: movable(T) {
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

    // Elements<T> is a read-only borrowed view, so filling a vector from it copies each
    // element; move-only element types must use push_back with explicit moves instead.
    public implicit Vector(Elements<T> xs) where T: copyable(T) {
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
