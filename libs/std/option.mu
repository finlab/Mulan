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
            Some(item): { return move item; }
            None: { }
        }
        return move fallback;
    }

    T unwrap() move {
        match move this {
            Some(item): { return move item; }
            None: { throw InvalidOperationError(); }
        }
        throw InvalidOperationError();
    }

    Option<U> map<U>((T) => U f) move {
        match move this {
            Some(item): { return Some(f(move item)); }
            None: { return None; }
        }
    }
}

public bool is_some<T>(Option<T> value) {
    return value.is_some();
}

public bool is_none<T>(Option<T> value) {
    return value.is_none();
}

public T unwrap_or<T>(Option<T> value, T fallback) {
    return (move value).unwrap_or(move fallback);
}
