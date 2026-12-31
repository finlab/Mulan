// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.vector;
use std.cursors;
use std.borrow;

// std.stack — LIFO task interface over the growable storage shared with std.vector.
//
// `Stack<T>` is a class handle like `Vector<T>`: copying the handle shares the same
// elements, and `clone()` makes an independent copy. The top of the stack is the back
// slot, so push/pop/peek touch the same slot and never shift elements. Storage, element
// lifecycle and reference-guard counts live in the shared `VectorState<T>`; structural
// edits (push/pop/clear) throw BorrowConflictException while a cursor or guard is active.

// The guard type is shared with Vector because both containers guard the same
// `VectorState<T>` storage; the alias keeps the container-specific BorrowGuard name.
public type StackBorrowGuard<T> where T: movable(T) = VectorBorrowGuard<T>;

// Read-only borrowed stack cursor in LIFO order (top first). Copying a cursor copies
// its position and retains the shared read guard; moving transfers the cursor and its
// guard.
public struct StackItemsCursor<T> : IConstRefCursor<T> where T: movable(T) {
private:
    VectorState<T> state;
    VectorBorrowGuard<T> guard;
    isize count;
    isize yielded;
    T* cur_ptr;

public:
    public StackItemsCursor(VectorState<T> state, isize count) {
        this.state = state;
        this.count = count;
        this.yielded = 0;
        this.cur_ptr = null;
        if this.state != null {
            if count < 0 or count > this.state.length() { throw IndexException(); }
            this.guard = VectorBorrowGuard<T>(state, false);
        }
    }

    public bool next() {
        if state == null or yielded >= count { cur_ptr = null; return false; }
        yielded += 1;
        // SAFETY: yielded <= count <= length and the read guard blocks reallocation.
        unsafe { cur_ptr = state.__raw_data() + (count - yielded); }
        return true;
    }

    public const ref T current() {
        if yielded <= 0 or yielded > count or cur_ptr == null { throw IndexException(); }
        // SAFETY: cur_ptr was set by next() to a live element slot.
        unsafe { return cur_ptr[0]; }
    }
}

// Mutable borrowed stack cursor in LIFO order.
public struct StackItemsMutCursor<T> : IRefCursor<T> where T: movable(T) {
private:
    VectorState<T> state;
    VectorBorrowGuard<T> guard;
    isize count;
    isize yielded;
    T* cur_ptr;

public:
    public StackItemsMutCursor(VectorState<T> state, isize count) {
        this.state = state;
        this.count = count;
        this.yielded = 0;
        this.cur_ptr = null;
        if this.state != null {
            if count < 0 or count > this.state.length() { throw IndexException(); }
            this.guard = VectorBorrowGuard<T>(state, true);
        }
    }

    public bool next() {
        if state == null or yielded >= count { cur_ptr = null; return false; }
        yielded += 1;
        // SAFETY: yielded <= count <= length and the write guard blocks reallocation.
        unsafe { cur_ptr = state.__raw_data() + (count - yielded); }
        return true;
    }

    public ref T current() {
        if yielded <= 0 or yielded > count or cur_ptr == null { throw IndexException(); }
        // SAFETY: cur_ptr was set by next() to a live element slot.
        unsafe { return cur_ptr[0]; }
    }
}

public class Stack<T> : IBorrowGuarded<StackBorrowGuard<T>> where T: movable(T) {
private:
    VectorState<T> state;

    private Stack(VectorState<T> state_value) {
        this.state = move state_value;
    }

public:
    public StackBorrowGuard<T> acquire_read() const {
        return VectorBorrowGuard<T>(state, false);
    }

    public StackBorrowGuard<T> acquire_write() {
        return VectorBorrowGuard<T>(state, true);
    }

    public Stack() {
        this.state = new VectorState<T>();
    }

    // Copies the elements in iteration order, so the last element becomes the top.
    public implicit Stack(Elements<T> xs) where T: copyable(T) {
        this.state = new VectorState<T>();
        const isize count = xs.length();
        this.state.reserve(count);
        for x in xs {
            this.state.push_back(x);
        }
    }

    public static Stack<T> with_capacity(isize capacity) {
        if capacity < 0 { throw InvalidOperationException(); }
        VectorState<T> st = new VectorState<T>(capacity);
        Stack<T> result = new Stack<T>(move st);
        return move result;
    }

    public isize length() const { return state.length(); }
    public isize capacity() const { return state.capacity(); }
    public bool is_empty() const { return state.is_empty(); }

    public void clear() { state.clear(); }

    public void push(T value) { state.push_back(move value); }
    public Option<T> pop() { return state.pop_back(); }
    public Option<T> peek() const where T: copyable(T) { return state.last(); }

    public Stack<T> clone() const where T: copyable(T) {
        VectorState<T> copied = state.clone();
        return new Stack<T>(move copied);
    }

    // Read-only borrowed item cursor in LIFO order (top first); holds a shared guard.
    public StackItemsCursor<T> items() const {
        const isize count = state.length();
        return StackItemsCursor<T>(state, count);
    }

    // Mutable borrowed item cursor in LIFO order; exclusive against other cursors and
    // structural edits.
    public StackItemsMutCursor<T> items_mut() {
        const isize count = state.length();
        return StackItemsMutCursor<T>(state, count);
    }
}
