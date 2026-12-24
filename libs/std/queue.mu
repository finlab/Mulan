// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.deque;
use std.cursors;
use std.borrow;

// std.queue — FIFO task interface over the ring storage shared with std.deque.
//
// `Queue<T>` is a class handle like `Deque<T>`: copying the handle shares the same
// elements, and `clone()` makes an independent copy. `push` adds at the back, `pop`
// removes from the front and `peek` reads the front; all three reuse the shared
// `DequeState<T>` ring storage (no second storage or extra state object). Structural
// edits (push/pop/clear) throw BorrowConflictException while a cursor or guard is active.

// The guard type is shared with Deque because both containers guard the same
// `DequeState<T>` storage; the alias keeps the container-specific BorrowGuard name.
public type QueueBorrowGuard<T> where T: movable(T) = DequeBorrowGuard<T>;

// Queue cursors traverse the same ring storage in the same FIFO order as Deque's
// logical order, so they are transparent aliases of the Deque cursors.
public type QueueItemsCursor<T> where T: movable(T) = DequeItemsCursor<T>;
public type QueueItemsMutCursor<T> where T: movable(T) = DequeItemsMutCursor<T>;

public class Queue<T> : IBorrowGuarded<QueueBorrowGuard<T>> where T: movable(T) {
private:
    DequeState<T> state;

    private Queue(DequeState<T> state_value) {
        this.state = move state_value;
    }

public:
    public QueueBorrowGuard<T> acquire_read() const {
        return DequeBorrowGuard<T>(state, false);
    }

    public QueueBorrowGuard<T> acquire_write() {
        return DequeBorrowGuard<T>(state, true);
    }

    public Queue() {
        this.state = new DequeState<T>();
    }

    // Copies the elements in iteration order, so the first element becomes the front.
    public implicit Queue(Elements<T> xs) where T: copyable(T) {
        this.state = new DequeState<T>();
        const isize count = xs.length();
        this.state.reserve(count);
        for x in xs {
            this.state.push_back(x);
        }
    }

    public static Queue<T> with_capacity(isize capacity) {
        if capacity < 0 { throw InvalidOperationException(); }
        DequeState<T> st = new DequeState<T>(capacity);
        Queue<T> result = new Queue<T>(move st);
        return move result;
    }

    public isize length() const { return state.length(); }
    public isize capacity() const { return state.capacity(); }
    public bool is_empty() const { return state.is_empty(); }

    public void clear() { state.clear(); }

    public void push(T value) { state.push_back(move value); }
    public Option<T> pop() { return state.pop_front(); }
    public Option<T> peek() const where T: copyable(T) { return state.first(); }

    public Queue<T> clone() const where T: copyable(T) {
        DequeState<T> copied = state.clone();
        return new Queue<T>(move copied);
    }

    // Read-only borrowed item cursor in FIFO order (front first); holds a shared guard.
    public QueueItemsCursor<T> items() const {
        const isize count = state.length();
        return DequeItemsCursor<T>(state, count);
    }

    // Mutable borrowed item cursor in FIFO order; exclusive against other cursors and
    // structural edits.
    public QueueItemsMutCursor<T> items_mut() {
        const isize count = state.length();
        return DequeItemsMutCursor<T>(state, count);
    }
}
