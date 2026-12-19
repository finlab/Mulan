// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

// std.interfaces — core indexing protocols.

// Read-only indexable view.
public interface IConstIndex<T> {
    isize length() const;
    T operator[](isize i) const;
}

// Mutable indexable view: the read-only view plus a `ref` element accessor.
public interface IIndex<T> : IConstIndex<T> {
    ref T operator[](isize i);
}
