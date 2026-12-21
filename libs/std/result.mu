// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

// std.result — helpers over the builtin `Result<T, E>` variant.
//
// `Result<T, E>()` follows the builtin variant default rule and constructs the first
// alternative: `Ok(T())`. Result has no neutral alternative, so an uninitialized/zeroed
// Result looks like a successful `Ok`; construct `Err(...)` explicitly when a failure
// value is intended, and do not rely on `Result<T, E>()` as a "missing" marker.

// Unit type: one zero-sized value, used as the success payload when a Result carries no
// value (`Result<Void, E>`).
public struct Void {}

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
            Err(_): { throw InvalidOperationError(); }
        }
        throw InvalidOperationError();
    }

    E unwrap_error() move {
        match move this {
            Ok(_): { throw InvalidOperationError(); }
            Err(error): { return error; }
        }
        throw InvalidOperationError();
    }

    // Alias of `unwrap_error` matching the `unwrap` / `unwrap_or` naming family.
    E unwrap_err() move {
        return (move this).unwrap_error();
    }

    Result<U, E> map<U>(delegate (T) => U f) move {
        if this.is_ok() { return Ok(f((move this).unwrap())); }
        match move this {
            Ok(_): { throw InvalidOperationError(); }
            Err(error): { return Err(move error); }
        }
        throw InvalidOperationError();
    }

    Result<T, F> map_err<F>(delegate (E) => F f) move {
        if not this.is_ok() { return Err(f((move this).unwrap_error())); }
        match move this {
            Ok(item): { return Ok(move item); }
            Err(_): { throw InvalidOperationError(); }
        }
        throw InvalidOperationError();
    }

    Result<U, E> and_then<U>(delegate (T) => Result<U, E> f) move {
        if this.is_ok() { return f((move this).unwrap()); }
        match move this {
            Ok(_): { throw InvalidOperationError(); }
            Err(error): { return Err(move error); }
        }
        throw InvalidOperationError();
    }

    Result<T, F> or_else<F>(delegate (E) => Result<T, F> f) move {
        if this.is_ok() {
            match move this {
                Ok(item): { return Ok(move item); }
                Err(_): { throw InvalidOperationError(); }
            }
            throw InvalidOperationError();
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
