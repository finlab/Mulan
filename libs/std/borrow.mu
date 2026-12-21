// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

// std.borrow — reference-guard protocol for layout-mutable containers.
//
// Fixed-storage sequences (T[N], T[], Elements<T>, immutable String) never use guards.
// Containers whose storage can be reallocated or whose slots can be destroyed/moved
// implement IBorrowGuarded<G>: acquire_read/acquire_write return a scoped guard value
// whose destruction releases the count. The compiler recognizes these interfaces:
// IBorrowManaged suppresses automatic class-header borrow checks; IBorrowGuarded drives
// for-in/local-ref guard acquisition. Guards protect layout only; element reads/writes
// are shallow aliases and are never checked.

public interface IBorrowManaged { }

public interface IBorrowGuarded<G> {
    G acquire_read() const;
    G acquire_write();
}
