// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.mem;

// std.core.utils — implicit prelude utilities: builtin Option/Result helpers, Void,
// and Box<T> unique heap ownership (13 S13.2.R01, option-result-api.md).
//
// Option<T>/Result<T, E> are compiler-builtin variants; their methods live here as
// extensions. Box<T> is an ordinary library struct with manual lifecycle hooks.

public struct Void {}

public const class ExpectationException : Exception {
public:
    const String message;

    ExpectationException(String message)
        : message(message) {
    }
}

public extend Result<T, E> {
    bool is_ok() const {
        match this {
            Ok(_): { return true; }
            Err(_): { return false; }
        }
        return false;
    }

    bool is_err() const {
        return not this.is_ok();
    }

    // Consuming extraction: copyable receivers are copied, move-only receivers need
    // `(move value).unwrap()` at the call site.
    T unwrap_or(T fallback) move {
        match move this {
            Ok(item): { return item; }
            Err(_): { }
        }
        return fallback;
    }

    T unwrap_or_else(delegate () => T fallback) move {
        match move this {
            Ok(item): { return item; }
            Err(_): { }
        }
        return fallback();
    }

    T unwrap() move {
        match move this {
            Ok(item): { return item; }
            Err(_): { throw InvalidOperationException(); }
        }
        throw InvalidOperationException();
    }

    T expect(String message) move {
        match move this {
            Ok(item): { return item; }
            Err(_): { throw new ExpectationException(message); }
        }
        throw new ExpectationException(message);
    }

    E unwrap_error() move {
        match move this {
            Ok(_): { throw InvalidOperationException(); }
            Err(error): { return error; }
        }
        throw InvalidOperationException();
    }

    E expect_error(String message) move {
        match move this {
            Ok(_): { throw new ExpectationException(message); }
            Err(error): { return error; }
        }
        throw new ExpectationException(message);
    }

    // Alias of `unwrap_error` matching the `unwrap` / `unwrap_or` naming family.
    E unwrap_err() move {
        return (move this).unwrap_error();
    }

    Result<U, E> map<U>(delegate (T) => U f) move {
        if this.is_ok() { return Ok(f((move this).unwrap())); }
        match move this {
            Ok(_): { throw InvalidOperationException(); }
            Err(error): { return Err(move error); }
        }
        throw InvalidOperationException();
    }

    Result<T, F> map_err<F>(delegate (E) => F f) move {
        if not this.is_ok() { return Err(f((move this).unwrap_error())); }
        match move this {
            Ok(item): { return Ok(move item); }
            Err(_): { throw InvalidOperationException(); }
        }
        throw InvalidOperationException();
    }

    Result<U, E> and_then<U>(delegate (T) => Result<U, E> f) move {
        if this.is_ok() { return f((move this).unwrap()); }
        match move this {
            Ok(_): { throw InvalidOperationException(); }
            Err(error): { return Err(move error); }
        }
        throw InvalidOperationException();
    }

    Result<T, F> or_else<F>(delegate (E) => Result<T, F> f) move {
        if this.is_ok() {
            match move this {
                Ok(item): { return Ok(move item); }
                Err(_): { throw InvalidOperationException(); }
            }
            throw InvalidOperationException();
        }
        return f((move this).unwrap_error());
    }

    bool is_ok_and(delegate (const ref T) => bool predicate) move {
        match move this {
            Ok(item): { return predicate(item); }
            Err(_): { return false; }
        }
        return false;
    }

    bool is_err_and(delegate (const ref E) => bool predicate) move {
        match move this {
            Ok(_): { return false; }
            Err(error): { return predicate(error); }
        }
        return false;
    }

    Result<T, E> inspect(delegate (const ref T) => void f) move {
        match move this {
            Ok(item): {
                f(item);
                return Ok(move item);
            }
            Err(error): { return Err(move error); }
        }
    }

    Result<T, E> inspect_err(delegate (const ref E) => void f) move {
        match move this {
            Ok(item): { return Ok(move item); }
            Err(error): {
                f(error);
                return Err(move error);
            }
        }
    }

    Option<T> ok() move {
        match move this {
            Ok(item): { return Some(move item); }
            Err(_): { return None; }
        }
        return None;
    }

    Option<E> err() move {
        match move this {
            Ok(_): { return None; }
            Err(error): { return Some(move error); }
        }
        return None;
    }
}

public extend Option<T> {
    bool is_some() const {
        match this {
            Some(_): { return true; }
            None: { return false; }
        }
        return false;
    }

    bool is_none() const {
        return not this.is_some();
    }

    // Consuming extraction: copyable receivers are copied, move-only receivers need
    // `(move value).unwrap()` at the call site.
    T unwrap_or(T fallback) move {
        match move this {
            Some(item): { return item; }
            None: { }
        }
        return fallback;
    }

    T unwrap_or_else(delegate () => T fallback) move {
        match move this {
            Some(item): { return item; }
            None: { }
        }
        return fallback();
    }

    T unwrap() move {
        match move this {
            Some(item): { return item; }
            None: { throw InvalidOperationException(); }
        }
        throw InvalidOperationException();
    }

    T expect(String message) move {
        match move this {
            Some(item): { return item; }
            None: { throw new ExpectationException(message); }
        }
        throw new ExpectationException(message);
    }

    Option<U> map<U>(delegate (T) => U f) move {
        if not this.is_some() { return None; }
        return Some(f((move this).unwrap()));
    }

    Option<U> and_then<U>(delegate (T) => Option<U> f) move {
        if not this.is_some() { return None; }
        return f((move this).unwrap());
    }

    Option<T> or_else(delegate () => Option<T> fallback) move {
        match move this {
            Some(item): { return Some(move item); }
            None: { return fallback(); }
        }
        return None;
    }

    Option<T> filter(delegate (const ref T) => bool predicate) move {
        match move this {
            Some(item): {
                if predicate(item) { return Some(move item); }
                return None;
            }
            None: { return None; }
        }
        return None;
    }

    bool is_some_and(delegate (const ref T) => bool predicate) move {
        match move this {
            Some(item): { return predicate(item); }
            None: { return false; }
        }
        return false;
    }

    bool is_none_or(delegate (const ref T) => bool predicate) move {
        match move this {
            Some(item): { return predicate(item); }
            None: { return true; }
        }
        return false;
    }

    Option<T> inspect(delegate (const ref T) => void f) move {
        match move this {
            Some(item): {
                f(item);
                return Some(move item);
            }
            None: { return None; }
        }
        return None;
    }

    Result<T, E> ok_or<E>(E error) move {
        if this.is_some() { return Ok((move this).unwrap()); }
        return Err(move error);
    }

    Result<T, E> ok_or_else<E>(delegate () => E error) move {
        if this.is_some() { return Ok((move this).unwrap()); }
        return Err(error());
    }
}

// ---------------------------------------------------------------------------
// Box<T>

// Unique heap ownership with a single pointer and no RC header (13 S13.2.R01);
// move-only, live Box is non-null, moved-from Box is unusable. The owned value
// is accessed explicitly through value/with/borrow/get/into_inner (no auto-deref
// or promoted members). Allocation failure raises OutOfMemoryException.
public nocopy struct Box<T> {
private:
    T* slot;

    private void __destroy() {
        T* current = slot;
        slot = null;
        if current == null { return; }
        // SAFETY: current points to the live constructed T owned by this Box.
        unsafe {
            destroy_at<T>(current);
            free_object<T>(current);
        }
    }

public:
    public Box(T value) where T: movable(T) {
        T* storage = null;
        // SAFETY: raw uninitialized storage for one T; construct_at below initializes it.
        unsafe { storage = alloc_object<T>(); }
        if storage == null { throw OutOfMemoryException(); }
        // SAFETY: storage owns uninitialized T storage; construct_at transfers value.
        unsafe {
            try {
                construct_at<T>(storage, move value);
            } catch (Exception error) {
                free_object<T>(storage);
                throw;
            }
        }
        slot = storage;
    }

    public Box(move Box<T> other) {
        slot = other.slot;
        other.slot = null;
    }

    public void operator=(move Box<T> other) {
        if &other == this { return; }
        __destroy();
        slot = other.slot;
        other.slot = null;
    }

    public ~Box() {
        __destroy();
    }

    // Read-only view; const-correct: a shared Box view exposes only const ref T.
    public const ref T value() const {
        // SAFETY: a live Box is non-null and owns a constructed T.
        unsafe { return *slot; }
    }

    // Scoped mutable access; the Box remains borrowed while body runs.
    public R with<R>(delegate (ref T) => R body) {
        // The callback borrows the owned value for its duration.
        // SAFETY: a live Box is non-null and owns a constructed T.
        unsafe { return body(*slot); }
    }

    // Explicit mutable reference accessor (rooted at the Box).
    public ref T borrow() {
        // SAFETY: a live Box is non-null and owns a constructed T.
        unsafe { return *slot; }
    }

    /// # Safety
    /// The returned pointer aliases the Box-owned value; it must not outlive the Box or
    /// be used while the Box is moved/destroyed.
    public unsafe T* get() {
        return slot;
    }

    // Consume the Box and move out the owned value; frees the allocation once.
    public T into_inner() move where T: movable(T) {
        T* storage = slot;
        if storage == null { throw InvalidOperationException(); }
        slot = null;
        // Extract the owned value, destroy the moved-from shell and release storage
        // exactly once on normal and exceptional exits.
        // SAFETY: storage holds the live T owned by this Box.
        unsafe {
            try {
                T extracted = move *storage;
                destroy_at<T>(storage);
                free_object<T>(storage);
                return move extracted;
            } catch (Exception error) {
                destroy_at<T>(storage);
                free_object<T>(storage);
                throw;
            }
        }
    }
}
