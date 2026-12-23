// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

// std.interfaces — core index and equality protocols.

// Equality protocol: equals must be an equivalence relation; for hash keys it must be
// consistent with IHash (equal values hash to the same digest).
public interface IEqual {
    bool equals(const ref Self other) const;
}

// Read-only indexable view.
public interface IConstIndex<T> {
    isize length() const;
    T operator[](isize i) const;
}

// Mutable indexable view: the read-only view plus a `ref` element accessor.
public interface IIndex<T> : IConstIndex<T> {
    ref T operator[](isize i);
}
