// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

// std.option — helpers over the builtin `Option<T>` variant.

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
            None: { throw InvalidOperationError(); }
        }
        throw InvalidOperationError();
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
        return Err(error);
    }

    Result<T, E> ok_or_else<E>(delegate () => E error) move {
        if this.is_some() { return Ok((move this).unwrap()); }
        return Err(error());
    }
}
