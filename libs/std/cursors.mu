// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

// std.cursors — cursor protocols, lazy cursor adapters, and the lambda-backed cursor.
//
// Value cursors yield owned values (`Option<T> next()`); borrowing cursors advance
// first and expose the current element through `current()`. Lazy adapters are concrete
// structs that implement the matching protocol; the chain methods are interface
// extension methods materialized per concrete cursor type.

public interface ICursor<T> {
    Option<T> next();

    // Collects the remaining elements into a dense array (consumes this cursor).
    // Requires T to be default-constructible and movable; checked when instantiated.
    T[] to_array() where T: (has_default(T) | is_reference(T)) & movable(T) {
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
public struct Cursor<T> : ICursor<T> {
    private delegate () => Option<T> next_fn;

    public Cursor(delegate () => Option<T> next_fn) {
        this.next_fn = next_fn;
    }

    public Option<T> next() {
        return this.next_fn();
    }
}

// ---------------------------------------------------------------------------
// Lazy adapter cursors. Each adapter only stores its inner cursor and state; chain
// methods live on ICursor<T> / IConstRefCursor<T> extensions below.

public struct FilterCursor<T, C> : ICursor<T> {
    private C inner;
    private delegate (const ref T) => bool predicate;

    public FilterCursor(C inner, delegate (const ref T) => bool predicate) {
        this.inner = move inner;
        this.predicate = predicate;
    }

    public Option<T> next() {
        while true {
            Option<T> item = this.inner.next();
            match move item {
                Some(value): {
                    if this.predicate(value) { return Some(move value); }
                }
                None: { return None; }
            }
        }
        return None;
    }
}

public struct MapCursor<T, U, C> : ICursor<U> {
    private C inner;
    private delegate (T) => U f;

    public MapCursor(C inner, delegate (T) => U f) {
        this.inner = move inner;
        this.f = f;
    }

    public Option<U> next() {
        Option<T> item = this.inner.next();
        match move item {
            Some(value): { return Some(this.f(move value)); }
            None: { return None; }
        }
        return None;
    }
}

public struct TakeCursor<T, C> : ICursor<T> {
    private C inner;
    private isize remaining;

    public TakeCursor(C inner, isize count) {
        if count < 0 { throw InvalidOperationError(); }
        this.inner = move inner;
        this.remaining = count;
    }

    public Option<T> next() {
        if this.remaining <= 0 { return None; }
        Option<T> item = this.inner.next();
        match move item {
            Some(value): {
                this.remaining -= 1;
                return Some(move value);
            }
            None: { this.remaining = 0; return None; }
        }
        return None;
    }
}

public struct SkipCursor<T, C> : ICursor<T> {
    private C inner;
    private isize to_skip;

    public SkipCursor(C inner, isize count) {
        if count < 0 { throw InvalidOperationError(); }
        this.inner = move inner;
        this.to_skip = count;
    }

    public Option<T> next() {
        while this.to_skip > 0 {
            Option<T> skipped = this.inner.next();
            match move skipped {
                Some(_): { this.to_skip -= 1; }
                None: {
                    this.to_skip = 0;
                    return None;
                }
            }
        }
        return this.inner.next();
    }
}

public struct TakeWhileCursor<T, C> : ICursor<T> {
    private C inner;
    private delegate (const ref T) => bool predicate;
    private bool done;

    public TakeWhileCursor(C inner, delegate (const ref T) => bool predicate) {
        this.inner = move inner;
        this.predicate = predicate;
        this.done = false;
    }

    public Option<T> next() {
        if this.done { return None; }
        Option<T> item = this.inner.next();
        match move item {
            Some(value): {
                if this.predicate(value) { return Some(move value); }
                this.done = true;
                return None;
            }
            None: { this.done = true; return None; }
        }
        return None;
    }
}

public struct SkipWhileCursor<T, C> : ICursor<T> {
    private C inner;
    private delegate (const ref T) => bool predicate;
    private bool skipping;

    public SkipWhileCursor(C inner, delegate (const ref T) => bool predicate) {
        this.inner = move inner;
        this.predicate = predicate;
        this.skipping = true;
    }

    public Option<T> next() {
        while this.skipping {
            Option<T> item = this.inner.next();
            match move item {
                Some(value): {
                    if not this.predicate(value) {
                        this.skipping = false;
                        return Some(move value);
                    }
                }
                None: {
                    this.skipping = false;
                    return None;
                }
            }
        }
        return this.inner.next();
    }
}

public struct InspectCursor<T, C> : ICursor<T> {
    private C inner;
    private delegate (const ref T) => void f;

    public InspectCursor(C inner, delegate (const ref T) => void f) {
        this.inner = move inner;
        this.f = f;
    }

    public Option<T> next() {
        Option<T> item = this.inner.next();
        match move item {
            Some(value): {
                this.f(value);
                return Some(move value);
            }
            None: { return None; }
        }
        return None;
    }
}

public struct FilterRefCursor<T, C> : IConstRefCursor<T> {
    private C inner;
    private delegate (const ref T) => bool predicate;
    private T* cur_ptr;

    public FilterRefCursor(C inner, delegate (const ref T) => bool predicate) {
        this.inner = move inner;
        this.predicate = predicate;
        this.cur_ptr = null;
    }

    public bool next() {
        while this.inner.next() {
            if this.predicate(this.inner.current()) {
                // SAFETY: only read through cur_ptr; inner storage is alive while this cursor lives.
                unsafe { this.cur_ptr = (&this.inner.current()) as T*; }
                return true;
            }
        }
        return false;
    }

    public const ref T current() {
        // SAFETY: next() stored a pointer to the current inner element.
        unsafe { return cur_ptr[0]; }
    }
}

public struct MapRefCursor<T, U, C> : ICursor<U> {
    private C inner;
    private delegate (const ref T) => U f;

    public MapRefCursor(C inner, delegate (const ref T) => U f) {
        this.inner = move inner;
        this.f = f;
    }

    public Option<U> next() {
        if not this.inner.next() { return None; }
        return Some(this.f(this.inner.current()));
    }
}

public struct TakeRefCursor<T, C> : IConstRefCursor<T> {
    private C inner;
    private isize remaining;
    private T* cur_ptr;

    public TakeRefCursor(C inner, isize count) {
        if count < 0 { throw InvalidOperationError(); }
        this.inner = move inner;
        this.remaining = count;
        this.cur_ptr = null;
    }

    public bool next() {
        if this.remaining <= 0 { return false; }
        if not this.inner.next() {
            this.remaining = 0;
            return false;
        }
        this.remaining -= 1;
        // SAFETY: only read through cur_ptr; inner storage is alive while this cursor lives.
        unsafe { this.cur_ptr = (&this.inner.current()) as T*; }
        return true;
    }

    public const ref T current() {
        // SAFETY: next() stored a pointer to the current inner element.
        unsafe { return cur_ptr[0]; }
    }
}

public struct SkipRefCursor<T, C> : IConstRefCursor<T> {
    private C inner;
    private isize to_skip;
    private T* cur_ptr;

    public SkipRefCursor(C inner, isize count) {
        if count < 0 { throw InvalidOperationError(); }
        this.inner = move inner;
        this.to_skip = count;
        this.cur_ptr = null;
    }

    public bool next() {
        while this.to_skip > 0 {
            if not this.inner.next() {
                this.to_skip = 0;
                return false;
            }
            this.to_skip -= 1;
        }
        if not this.inner.next() { return false; }
        // SAFETY: only read through cur_ptr; inner storage is alive while this cursor lives.
        unsafe { this.cur_ptr = (&this.inner.current()) as T*; }
        return true;
    }

    public const ref T current() {
        // SAFETY: next() stored a pointer to the current inner element.
        unsafe { return cur_ptr[0]; }
    }
}

public struct TakeWhileRefCursor<T, C> : IConstRefCursor<T> {
    private C inner;
    private delegate (const ref T) => bool predicate;
    private bool done;
    private T* cur_ptr;

    public TakeWhileRefCursor(C inner, delegate (const ref T) => bool predicate) {
        this.inner = move inner;
        this.predicate = predicate;
        this.done = false;
        this.cur_ptr = null;
    }

    public bool next() {
        if this.done { return false; }
        if not this.inner.next() {
            this.done = true;
            return false;
        }
        if this.predicate(this.inner.current()) {
            // SAFETY: only read through cur_ptr; inner storage is alive while this cursor lives.
        unsafe { this.cur_ptr = (&this.inner.current()) as T*; }
            return true;
        }
        this.done = true;
        return false;
    }

    public const ref T current() {
        // SAFETY: next() stored a pointer to the current inner element.
        unsafe { return cur_ptr[0]; }
    }
}

public struct SkipWhileRefCursor<T, C> : IConstRefCursor<T> {
    private C inner;
    private delegate (const ref T) => bool predicate;
    private bool skipping;
    private T* cur_ptr;

    public SkipWhileRefCursor(C inner, delegate (const ref T) => bool predicate) {
        this.inner = move inner;
        this.predicate = predicate;
        this.skipping = true;
        this.cur_ptr = null;
    }

    public bool next() {
        while this.skipping {
            if not this.inner.next() {
                this.skipping = false;
                return false;
            }
            if not this.predicate(this.inner.current()) {
                this.skipping = false;
                // SAFETY: only read through cur_ptr; inner storage is alive while this cursor lives.
                unsafe { this.cur_ptr = (&this.inner.current()) as T*; }
                return true;
            }
        }
        if not this.inner.next() { return false; }
        // SAFETY: only read through cur_ptr; inner storage is alive while this cursor lives.
        unsafe { this.cur_ptr = (&this.inner.current()) as T*; }
        return true;
    }

    public const ref T current() {
        // SAFETY: next() stored a pointer to the current inner element.
        unsafe { return cur_ptr[0]; }
    }
}

public struct InspectRefCursor<T, C> : IConstRefCursor<T> {
    private C inner;
    private delegate (const ref T) => void f;
    private T* cur_ptr;

    public InspectRefCursor(C inner, delegate (const ref T) => void f) {
        this.inner = move inner;
        this.f = f;
        this.cur_ptr = null;
    }

    public bool next() {
        if not this.inner.next() { return false; }
        // SAFETY: only read through cur_ptr; inner storage is alive while this cursor lives.
        unsafe { this.cur_ptr = (&this.inner.current()) as T*; }
        this.f(this.inner.current());
        return true;
    }

    public const ref T current() {
        // SAFETY: next() stored a pointer to the current inner element.
        unsafe { return cur_ptr[0]; }
    }
}

// ---------------------------------------------------------------------------
// Interface extension methods: every cursor implementing the protocol gets the
// lazy adapter chain.

public extend ICursor<T> {
    FilterCursor<T, Self> filter(delegate (const ref T) => bool predicate) move {
        return FilterCursor<T, Self>(move this, predicate);
    }

    MapCursor<T, U, Self> map<U>(delegate (T) => U f) move {
        return MapCursor<T, U, Self>(move this, f);
    }

    TakeCursor<T, Self> take(isize count) move {
        return TakeCursor<T, Self>(move this, count);
    }

    SkipCursor<T, Self> skip(isize count) move {
        return SkipCursor<T, Self>(move this, count);
    }

    TakeWhileCursor<T, Self> take_while(delegate (const ref T) => bool predicate) move {
        return TakeWhileCursor<T, Self>(move this, predicate);
    }

    SkipWhileCursor<T, Self> skip_while(delegate (const ref T) => bool predicate) move {
        return SkipWhileCursor<T, Self>(move this, predicate);
    }

    InspectCursor<T, Self> inspect(delegate (const ref T) => void f) move {
        return InspectCursor<T, Self>(move this, f);
    }
}

public extend IConstRefCursor<T> {
    FilterRefCursor<T, Self> filter(delegate (const ref T) => bool predicate) move {
        return FilterRefCursor<T, Self>(move this, predicate);
    }

    MapRefCursor<T, U, Self> map<U>(delegate (const ref T) => U f) move {
        return MapRefCursor<T, U, Self>(move this, f);
    }

    TakeRefCursor<T, Self> take(isize count) move {
        return TakeRefCursor<T, Self>(move this, count);
    }

    SkipRefCursor<T, Self> skip(isize count) move {
        return SkipRefCursor<T, Self>(move this, count);
    }

    TakeWhileRefCursor<T, Self> take_while(
        delegate (const ref T) => bool predicate) move {
        return TakeWhileRefCursor<T, Self>(move this, predicate);
    }

    SkipWhileRefCursor<T, Self> skip_while(
        delegate (const ref T) => bool predicate) move {
        return SkipWhileRefCursor<T, Self>(move this, predicate);
    }

    InspectRefCursor<T, Self> inspect(delegate (const ref T) => void f) move {
        return InspectRefCursor<T, Self>(move this, f);
    }

    // Collects the remaining borrowed elements by copying them into a dense array.
    // Requires T to be copyable and default-constructible; checked when called.
    T[] to_array() move where T: copyable(T) & (has_default(T) | is_reference(T)) & movable(T) {
        T[] buffer = new T[0];
        isize length = 0;
        while this.next() {
            T value = this.current();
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
        T[] result = new T[length];
        // SAFETY: i < length <= buffer.length(); elements move into the exact-size result.
        unsafe {
            for i in 0..length { result[i] = move buffer[i]; }
        }
        return result;
    }
}
