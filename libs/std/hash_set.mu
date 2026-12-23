// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.hash_map;
use std.hash;
use std.interfaces;
use std.borrow;
use std.cursors;

// std.hash_set — set adapter over the shared HashMap<K, Void> table.
//
// See spec/lib_spec/hash-set-api.md. No second table implementation: element keys live
// in the underlying HashMapState; the set exposes set operations and a read-only key
// cursor (HashSetItemsCursor is a transparent alias of HashMapKeysCursor<K, Void>).

public type HashSetBorrowGuard<K> where K: movable(K) & IEqual & IHash =
    HashMapBorrowGuard<K, Void>;

public type HashSetItemsCursor<K> where K: movable(K) & IEqual & IHash =
    HashMapKeysCursor<K, Void>;

public class HashSet<K> : IBorrowGuarded<HashSetBorrowGuard<K>>
where K: movable(K) & IEqual & IHash {
private:
    HashMap<K, Void> map;

    private HashSet(HashMap<K, Void> map_value) {
        this.map = move map_value;
    }

public:
    public HashSetBorrowGuard<K> acquire_read() const {
        return map.acquire_read();
    }

    public HashSetBorrowGuard<K> acquire_write() {
        return map.acquire_write();
    }

    // Default seed comes from OS entropy; slots allocate on first insert.
    public HashSet() {
        this.map = HashMap<K, Void>();
    }

    // Deterministic entry point for tests/reproduction. Fixed seeds do not defend
    // against HashDoS on untrusted keys.
    public static HashSet<K> with_seed(ulong seed) {
        HashMap<K, Void> m = HashMap<K, Void>.with_seed(seed);
        HashSet<K> result = new HashSet<K>(move m);
        return move result;
    }

    public isize length() const { return map.length(); }
    public bool is_empty() const { return map.is_empty(); }
    public void clear() { map.clear(); }

    // Inserts `key`; returns true when it was newly added, false when an equal element
    // already exists (the stored element is kept and `key` is destroyed).
    public bool insert(K key) {
        Option<Void> previous = map.insert(move key, Void());
        return not previous.is_some();
    }

    // Removes an element equal to `key`; returns true when an element was removed.
    public bool remove(K key) {
        Option<Void> removed = map.remove(move key);
        return removed.is_some();
    }

    public bool contains(K key) const {
        return map.contains_key(key);
    }

    public HashSet<K> clone() const where K: copyable(K) {
        HashMap<K, Void> copied = map.clone();
        return new HashSet<K>(move copied);
    }

    // Read-only borrowed item cursor; iteration order is unspecified.
    public HashSetItemsCursor<K> items() const {
        return map.keys();
    }
}
