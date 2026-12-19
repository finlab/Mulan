// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

// std.result — helpers over the builtin `Result<T, E>` variant.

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

    T unwrap() move {
        match move this {
            Ok(item): { return item; }
            Err(_): { throw InvalidOperationError(); }
        }
        throw InvalidOperationError();
    }

    Result<U, E> map<U>((T) => U f) move {
        if not this.is_ok() {
            match move this {
                Ok(_): { throw InvalidOperationError(); }
                Err(error): { return Err(error); }
            }
            throw InvalidOperationError();
        }
        return Ok(f((move this).unwrap()));
    }
}

public bool is_ok<T, E>(Result<T, E> value) {
    return value.is_ok();
}

public bool is_err<T, E>(Result<T, E> value) {
    return value.is_err();
}

public T unwrap_or<T, E>(Result<T, E> value, T fallback) {
    return (move value).unwrap_or(move fallback);
}
