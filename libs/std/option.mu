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

    T unwrap() move {
        match move this {
            Some(item): { return item; }
            None: { throw InvalidOperationError(); }
        }
        throw InvalidOperationError();
    }

    Option<U> map<U>((T) => U f) move {
        if not this.is_some() { return None; }
        return Some(f((move this).unwrap()));
    }
}
