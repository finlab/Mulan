// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.cursors;

// std.algorithm — terminal algorithms attached to the cursor protocols.
//
// These methods consume the cursor and return a value; container-specific in-place
// algorithms (sort/reverse/...) live in their own later sections and operate on
// indexed containers.

public extend ICursor<T> {
    isize count() move {
        isize total = 0;
        while true {
            Option<T> item = this.next();
            match move item {
                Some(_): { total += 1; }
                None: { break; }
            }
        }
        return total;
    }

    U fold<U>(U init, delegate (U, const ref T) => U f) move {
        U acc = move init;
        while true {
            Option<T> item = this.next();
            match move item {
                Some(value): {
                    U next_acc = f(move acc, value);
                    acc = move next_acc;
                }
                None: { break; }
            }
        }
        return move acc;
    }

    void for_each(delegate (const ref T) => void f) move {
        while true {
            Option<T> item = this.next();
            match move item {
                Some(value): { f(value); }
                None: { break; }
            }
        }
    }

    bool any(delegate (const ref T) => bool predicate) move {
        while true {
            Option<T> item = this.next();
            match move item {
                Some(value): {
                    if predicate(value) { return true; }
                }
                None: { break; }
            }
        }
        return false;
    }

    bool all(delegate (const ref T) => bool predicate) move {
        while true {
            Option<T> item = this.next();
            match move item {
                Some(value): {
                    if not predicate(value) { return false; }
                }
                None: { break; }
            }
        }
        return true;
    }

    Option<isize> find_index(delegate (const ref T) => bool predicate) move {
        isize index = 0;
        while true {
            Option<T> item = this.next();
            match move item {
                Some(value): {
                    if predicate(value) { return Some(index); }
                    index += 1;
                }
                None: { break; }
            }
        }
        return None;
    }
}

public extend IConstRefCursor<T> {
    isize count() move {
        isize total = 0;
        while this.next() {
            total += 1;
        }
        return total;
    }

    U fold<U>(U init, delegate (U, const ref T) => U f) move {
        U acc = move init;
        while this.next() {
            U next_acc = f(move acc, this.current());
            acc = move next_acc;
        }
        return move acc;
    }

    void for_each(delegate (const ref T) => void f) move {
        while this.next() {
            f(this.current());
        }
    }

    bool any(delegate (const ref T) => bool predicate) move {
        while this.next() {
            if predicate(this.current()) { return true; }
        }
        return false;
    }

    bool all(delegate (const ref T) => bool predicate) move {
        while this.next() {
            if not predicate(this.current()) { return false; }
        }
        return true;
    }

    Option<isize> find_index(delegate (const ref T) => bool predicate) move {
        isize index = 0;
        while this.next() {
            if predicate(this.current()) { return Some(index); }
            index += 1;
        }
        return None;
    }
}
