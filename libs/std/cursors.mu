// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

// std.cursors — cursor protocols and the lambda-backed value cursor adapter.

// Value cursor: advances and returns the next element, or None at the end.
public interface ICursor<T> {
    Option<T> next();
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
public struct Cursor<T> : ICursor<T> {
    private delegate () => Option<T> next_fn;

    public Cursor(delegate () => Option<T> next_fn) {
        this.next_fn = next_fn;
    }

    public Option<T> next() {
        return this.next_fn();
    }
}
