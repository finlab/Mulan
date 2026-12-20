// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

// std.cursors — cursor protocols and the lambda-backed value cursor adapter.

// Value cursor: advances and returns the next element, or None at the end.
// The element type must be default-constructible and movable because the default
// `to_array` collects into a dense dynamic array.
public interface ICursor<T: has_default(T) & movable(T)> {
    Option<T> next();

    // Collects the remaining elements into a dense array (consumes this cursor).
    T[] to_array() {
        T[] buffer = new T[0];
        isize length = 0;
        while true {
            Option<T> current = next();
            match move current {
                Some(value): {
                    if length == buffer.length() {
                        isize capacity = buffer.length() * 2;
                        if capacity < 4 { capacity = 4; }
                        T[] grown = new T[capacity];
                        // SAFETY: i < length <= buffer.length(); elements move into fresh storage.
                        unsafe {
                            for i in 0..length { grown[i] = move buffer[i]; }
                        }
                        buffer = move grown;
                    }
                    buffer[length] = move value;
                    length += 1;
                }
                None: { break; }
            }
        }
        T[] result = new T[length];
        // SAFETY: i < length <= buffer.length(); elements move into the exact-size result.
        unsafe {
            for i in 0..length { result[i] = move buffer[i]; }
        }
        return result;
    }
}

// Borrowing cursors: advance first, then read the current element through a reference.
public interface IRefCursor<T> {
    bool next();
    ref T current();
}

public interface IConstRefCursor<T> {
    bool next();
    const ref T current();
}

// Wraps a `delegate () => Option<T>` (usually a capturing lambda) as an ICursor.
// The cursor owns the delegate; copying it shares the closure environment (delegate
// semantics), while `next()` advances the shared closure state.
public struct Cursor<T: has_default(T) & movable(T)> : ICursor<T> {
    private delegate () => Option<T> next_fn;

    public Cursor(delegate () => Option<T> next_fn) {
        this.next_fn = next_fn;
    }

    public Option<T> next() {
        return this.next_fn();
    }
}
