// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.hash;
use std.interfaces;
use std.mem;
use std.random;
use std.sync;

// std.concurrent — shared containers for parallel builds (concurrent-api.md).
//
// `ConcurrentMap<K, V>` / `ConcurrentSet<K>` use a fixed power-of-two shard table
// (`Mutex` per shard); each shard is an open-addressed table with linear probing and
// backward-shift deletion, independent from the non-sendable `std.hash_map` handle API.
// `ConcurrentStack<T>` is a growable buffer protected by a single mutex. All public
// operations are `const`; callbacks run synchronously while the shard/stack lock is held
// and must not reenter the same container.

extern ulong muc_rt_hardware_concurrency();

// Default shard count: clamp(next_pow2(hw_concurrency), 1, 64).
private isize __default_shards() {
    ulong cpus = 1ul;
    // SAFETY: runtime hardware concurrency query has no preconditions.
    unsafe { cpus = muc_rt_hardware_concurrency(); }
    if cpus < 1ul { cpus = 1ul; }
    isize shards = 1;
    while (shards as ulong) < cpus {
        shards *= 2;
    }
    if shards > 64 { shards = 64; }
    return shards;
}

internal struct __ConcurrentTable<K, V>
where K: movable(K) & IEqual & IHash & (is_value(K) | is_reference(K)),
      V: movable(V) & (is_value(V) | is_reference(V)) {
private:
    isize cap;
    isize len;
    K* keys;
    V* values;
    ulong* hashes;  // 0 = empty; stored hash maps 0 -> 1

    private K* __alloc_keys(isize capacity) const {
        if capacity <= 0 { return null; }
        // SAFETY: raw storage for capacity K slots; only live slots are constructed.
        unsafe { return alloc_object_array<K>(capacity); }
    }

    private V* __alloc_values(isize capacity) const {
        if capacity <= 0 { return null; }
        // SAFETY: raw storage for capacity V slots; only live slots are constructed.
        unsafe { return alloc_object_array<V>(capacity); }
    }

    private ulong* __alloc_hashes(isize capacity) const {
        if capacity <= 0 { return null; }
        ulong* block = null;
        // SAFETY: raw storage for capacity ulong slots.
        unsafe { block = alloc_object_array<ulong>(capacity); }
        isize i = 0;
        while i < capacity {
            // SAFETY: block has capacity raw ulong slots; construct_at zeroes each slot.
            unsafe { construct_at<ulong>(block + i); }
            i += 1;
        }
        return block;
    }

    private void __free_keys(K* block, isize capacity) const {
        if block == null { return; }
        // SAFETY: block came from __alloc_keys(capacity) and is freed once.
        unsafe { free_object_array<K>(block, capacity); }
    }

    private void __free_values(V* block, isize capacity) const {
        if block == null { return; }
        // SAFETY: block came from __alloc_values(capacity) and is freed once.
        unsafe { free_object_array<V>(block, capacity); }
    }

    private void __free_hashes(ulong* block, isize capacity) const {
        if block == null { return; }
        // SAFETY: block came from __alloc_hashes(capacity) and is freed once.
        unsafe { free_object_array<ulong>(block, capacity); }
    }

    private isize __grow_capacity(isize needed) const {
        if needed < 0 { throw OutOfMemoryError(); }
        const isize maximum = 0x7FFFFFFFFFFFFFFF as isize;
        const isize key_size = sizeof(K) as isize;
        const isize value_size = sizeof(V) as isize;
        const isize hash_size = sizeof(ulong) as isize;
        if key_size > 0 and needed > maximum / key_size { throw OutOfMemoryError(); }
        if value_size > 0 and needed > maximum / value_size { throw OutOfMemoryError(); }
        if hash_size > 0 and needed > maximum / hash_size { throw OutOfMemoryError(); }
        isize capacity = cap;
        if capacity < 8 { capacity = 8; }
        while capacity < needed {
            if capacity > maximum / 2 { throw OutOfMemoryError(); }
            capacity *= 2;
        }
        if capacity == cap {
            if capacity > maximum / 2 { throw OutOfMemoryError(); }
            capacity *= 2;
        }
        if key_size > 0 and capacity > maximum / key_size { throw OutOfMemoryError(); }
        if value_size > 0 and capacity > maximum / value_size { throw OutOfMemoryError(); }
        if hash_size > 0 and capacity > maximum / hash_size { throw OutOfMemoryError(); }
        return capacity;
    }

    private void __destroy_all_entries() {
        if cap <= 0 or hashes == null { len = 0; return; }
        // SAFETY: destroys each constructed live slot and clears its hash marker.
        unsafe {
            isize i = 0;
            while i < cap {
                if hashes[i] != 0ul {
                    destroy_at<K>(keys + i);
                    destroy_at<V>(values + i);
                    hashes[i] = 0ul;
                }
                i += 1;
            }
        }
        len = 0;
    }

    private void __cleanup_new_table(K* ks, V* vs, ulong* hs, isize capacity) const {
        if hs != null {
            isize i = 0;
            while i < capacity {
                ulong h = 0ul;
                // SAFETY: hs was initialized by __alloc_hashes(capacity).
                unsafe { h = hs[i]; }
                if h != 0ul {
                    // SAFETY: a nonzero hash marks both objects constructed.
                    unsafe {
                        destroy_at<K>(ks + i);
                        destroy_at<V>(vs + i);
                    }
                }
                i += 1;
            }
            __free_hashes(hs, capacity);
        }
        __free_keys(ks, capacity);
        __free_values(vs, capacity);
    }

    // Rebuilds by moving entries according to their stored hash; basic guarantee on a
    // throwing move hook.
    private void __reallocate(isize new_cap) {
        K* new_keys = null;
        V* new_values = null;
        ulong* new_hashes = null;
        try {
            new_keys = __alloc_keys(new_cap);
            new_values = __alloc_values(new_cap);
            new_hashes = __alloc_hashes(new_cap);
        } catch (Error e) {
            __cleanup_new_table(new_keys, new_values, new_hashes, new_cap);
            throw;
        } catch (Exception e) {
            __cleanup_new_table(new_keys, new_values, new_hashes, new_cap);
            throw;
        }
        try {
            const isize mask = new_cap - 1;
            isize i = 0;
            while i < cap {
                ulong stored = 0ul;
                // SAFETY: i < cap, old hashes[i] initialized.
                unsafe { stored = hashes[i]; }
                if stored != 0ul {
                    isize slot = (stored & (mask as ulong)) as isize;
                    bool occupied = true;
                    while occupied {
                        ulong slot_hash = 0ul;
                        // SAFETY: slot in [0, new_cap), new_hashes initialized.
                        unsafe { slot_hash = new_hashes[slot]; }
                        if slot_hash == 0ul {
                            occupied = false;
                        } else {
                            slot = (slot + 1) & mask;
                        }
                    }
                    // SAFETY: new table has new_cap raw slots; old slot i is live.
                    unsafe { construct_at<K>(new_keys + slot, move *(keys + i)); }
                    try {
                        // SAFETY: new_values[slot] is raw storage; old values[i] is live.
                        unsafe { construct_at<V>(new_values + slot, move *(values + i)); }
                    } catch (Error e) {
                        // SAFETY: key at new slot was constructed; value was not.
                        unsafe { destroy_at<K>(new_keys + slot); }
                        throw;
                    } catch (Exception e) {
                        // SAFETY: key at new slot was constructed; value was not.
                        unsafe { destroy_at<K>(new_keys + slot); }
                        throw;
                    }
                    // SAFETY: both objects at new slot constructed; publish its hash.
                    unsafe { new_hashes[slot] = stored; }
                }
                i += 1;
            }
        } catch (Error e) {
            __cleanup_new_table(new_keys, new_values, new_hashes, new_cap);
            throw;
        } catch (Exception e) {
            __cleanup_new_table(new_keys, new_values, new_hashes, new_cap);
            throw;
        }
        if cap > 0 and hashes != null {
            // SAFETY: destroy every moved-from old slot before releasing its blocks.
            unsafe {
                isize i = 0;
                while i < cap {
                    if hashes[i] != 0ul {
                        destroy_at<K>(keys + i);
                        destroy_at<V>(values + i);
                    }
                    i += 1;
                }
            }
        }
        __free_keys(keys, cap);
        __free_values(values, cap);
        __free_hashes(hashes, cap);
        keys = new_keys;
        values = new_values;
        hashes = new_hashes;
        cap = new_cap;
    }

    private isize __find_slot(const ref K key, ulong stored) const {
        if cap <= 0 { return -1; }
        const isize mask = cap - 1;
        isize slot = (stored & (mask as ulong)) as isize;
        while true {
            ulong slot_hash = 0ul;
            // SAFETY: slot is within the allocated hash array.
            unsafe { slot_hash = hashes[slot]; }
            if slot_hash == 0ul { return -1; }
            if slot_hash == stored {
                bool equal = false;
                // SAFETY: matching nonzero hash marks a constructed key slot.
                unsafe { equal = keys[slot].equals(key); }
                if equal { return slot; }
            }
            slot = (slot + 1) & mask;
        }
        return -1;
    }

    private isize __empty_slot(ulong stored) const {
        const isize mask = cap - 1;
        isize slot = (stored & (mask as ulong)) as isize;
        while true {
            ulong slot_hash = 0ul;
            // SAFETY: slot is within the allocated hash array.
            unsafe { slot_hash = hashes[slot]; }
            if slot_hash == 0ul { return slot; }
            slot = (slot + 1) & mask;
        }
        return -1;
    }

    private bool __needs_grow() const {
        if cap == 0 { return true; }
        const isize limit = cap - (cap >> 2);
        return len >= limit;
    }

    private void __backward_shift(isize hole) {
        const isize mask = cap - 1;
        // SAFETY: hole is a live slot within the table.
        unsafe { hashes[hole] = 0ul; }
        isize j = (hole + 1) & mask;
        while true {
            ulong stored = 0ul;
            // SAFETY: j is within the allocated hash array.
            unsafe { stored = hashes[j]; }
            if stored == 0ul { return; }
            const isize home = (stored & (mask as ulong)) as isize;
            if (((hole - home) & mask) < ((j - home) & mask)) {
                // SAFETY: hole is empty; j is a live constructed slot.
                unsafe { construct_at<K>(keys + hole, move *(keys + j)); }
                try {
                    // SAFETY: values[hole] is raw storage; j's value is constructed.
                    unsafe { construct_at<V>(values + hole, move *(values + j)); }
                } catch (Error e) {
                    // SAFETY: value construction failed; destroy the moved key.
                    unsafe { destroy_at<K>(keys + hole); }
                    throw;
                } catch (Exception e) {
                    // SAFETY: value construction failed; destroy the moved key.
                    unsafe { destroy_at<K>(keys + hole); }
                    throw;
                }
                // SAFETY: both objects moved to hole; destroy the moved-from source.
                unsafe {
                    destroy_at<K>(keys + j);
                    destroy_at<V>(values + j);
                    hashes[hole] = stored;
                    hashes[j] = 0ul;
                }
                hole = j;
            }
            j = (j + 1) & mask;
        }
    }

public:
    public __ConcurrentTable() {
        cap = 0;
        len = 0;
        keys = null;
        values = null;
        hashes = null;
    }

    public isize length() const { return len; }
    public bool is_empty() const { return len == 0; }

    public Option<V> __get(const ref K key, ulong stored) const where V: copyable(V) {
        if cap <= 0 { return None; }
        const isize slot = __find_slot(key, stored);
        if slot < 0 { return None; }
        // SAFETY: a found slot is live and holds a constructed value.
        unsafe { return Some(values[slot]); }
    }

    public bool __contains(const ref K key, ulong stored) const {
        if cap <= 0 { return false; }
        return __find_slot(key, stored) >= 0;
    }

    public Option<V> __insert(K key, V value, ulong stored) {
        if cap > 0 {
            const isize found = __find_slot(key, stored);
            if found >= 0 {
                // SAFETY: found is a live slot; move the old value out and assign the new one.
                Option<V> previous = unsafe { Some(move *(values + found)) };
                // SAFETY: the slot remains constructed; move-assign the new value.
                unsafe { values[found] = move value; }
                return move previous;
            }
        }
        if __needs_grow() {
            __reallocate(__grow_capacity(len + 1));
        }
        const isize slot = __empty_slot(stored);
        // SAFETY: slot is an empty raw slot; construct the key first.
        unsafe { construct_at<K>(keys + slot, move key); }
        try {
            // SAFETY: slot's key is constructed; construct the value in raw storage.
            unsafe { construct_at<V>(values + slot, move value); }
        } catch (Error e) {
            // SAFETY: only the key was constructed at slot; destroy it before unwinding.
            unsafe { destroy_at<K>(keys + slot); }
            throw;
        } catch (Exception e) {
            // SAFETY: only the key was constructed at slot; destroy it before unwinding.
            unsafe { destroy_at<K>(keys + slot); }
            throw;
        }
        // SAFETY: both objects are constructed; publish the stored hash.
        unsafe { hashes[slot] = stored; }
        len += 1;
        return None;
    }

    public bool __insert_new(K key, V value, ulong stored) {
        if cap > 0 {
            const isize found = __find_slot(key, stored);
            if found >= 0 { return false; }
        }
        if __needs_grow() {
            __reallocate(__grow_capacity(len + 1));
        }
        const isize slot = __empty_slot(stored);
        // SAFETY: slot is an empty raw slot; construct the key first.
        unsafe { construct_at<K>(keys + slot, move key); }
        try {
            // SAFETY: slot's key is constructed; construct the value in raw storage.
            unsafe { construct_at<V>(values + slot, move value); }
        } catch (Error e) {
            // SAFETY: only the key was constructed at slot; destroy it before unwinding.
            unsafe { destroy_at<K>(keys + slot); }
            throw;
        } catch (Exception e) {
            // SAFETY: only the key was constructed at slot; destroy it before unwinding.
            unsafe { destroy_at<K>(keys + slot); }
            throw;
        }
        // SAFETY: both objects are constructed; publish the stored hash.
        unsafe { hashes[slot] = stored; }
        len += 1;
        return true;
    }

    public bool __get_or_insert(K key, delegate () => V factory, ulong stored) {
        if cap > 0 {
            const isize found = __find_slot(key, stored);
            if found >= 0 { return false; }
        }
        if __needs_grow() {
            __reallocate(__grow_capacity(len + 1));
        }
        const isize slot = __empty_slot(stored);
        V built = factory();
        // SAFETY: slot is an empty raw slot; construct the key first.
        unsafe { construct_at<K>(keys + slot, move key); }
        try {
            // SAFETY: slot's key is constructed; construct the factory value in raw storage.
            unsafe { construct_at<V>(values + slot, move built); }
        } catch (Error e) {
            // SAFETY: only the key was constructed at slot; destroy it before unwinding.
            unsafe { destroy_at<K>(keys + slot); }
            throw;
        } catch (Exception e) {
            // SAFETY: only the key was constructed at slot; destroy it before unwinding.
            unsafe { destroy_at<K>(keys + slot); }
            throw;
        }
        // SAFETY: both objects are constructed; publish the stored hash.
        unsafe { hashes[slot] = stored; }
        len += 1;
        return true;
    }

    public Option<V> __remove(const ref K key, ulong stored) {
        if cap <= 0 { return None; }
        const isize slot = __find_slot(key, stored);
        if slot < 0 { return None; }
        // SAFETY: slot is live; move the value out then destroy both objects.
        Option<V> removed = unsafe { Some(move *(values + slot)) };
        // SAFETY: key/value slot was constructed and is now moved-from/destroyed.
        unsafe {
            destroy_at<K>(keys + slot);
            destroy_at<V>(values + slot);
        }
        len -= 1;
        __backward_shift(slot);
        return move removed;
    }

    public Option<R> __with<R>(const ref K key, ulong stored,
                               delegate (const ref V) => R body) const {
        if cap <= 0 { return None; }
        const isize slot = __find_slot(key, stored);
        if slot < 0 { return None; }
        // SAFETY: a found live slot's value ref does not outlive this call.
        unsafe {
            const ref V value = values[slot];
            return Some(body(value));
        }
    }

    public void __clear() {
        __destroy_all_entries();
    }

    public void __for_each(delegate (const ref K, const ref V) => void body) const {
        if cap <= 0 { return; }
        // SAFETY: live slots hold constructed key/value pairs; body runs under the holder's lock.
        unsafe {
            isize i = 0;
            while i < cap {
                if hashes[i] != 0ul {
                    const ref K key = keys[i];
                    const ref V value = values[i];
                    body(key, value);
                }
                i += 1;
            }
        }
    }

    public void __for_each_key(delegate (const ref K) => void body) const {
        if cap <= 0 { return; }
        // SAFETY: live slots hold constructed keys; body runs under the holder's lock.
        unsafe {
            isize i = 0;
            while i < cap {
                if hashes[i] != 0ul {
                    const ref K key = keys[i];
                    body(key);
                }
                i += 1;
            }
        }
    }

    public void __release() {
        __destroy_all_entries();
        __free_keys(keys, cap);
        __free_values(values, cap);
        __free_hashes(hashes, cap);
        keys = null;
        values = null;
        hashes = null;
        cap = 0;
        len = 0;
    }
}

public shared class ConcurrentStack<T> where T: movable(T) & sendable(T) {
private:
    Mutex<GrowableBuffer<T>> __items;

public:
    public ConcurrentStack() {
        __items = Mutex<GrowableBuffer<T>>(GrowableBuffer<T>());
    }

    public void push(T value) const {
        MutexGuard<GrowableBuffer<T>> guard = __items.lock();
        ref GrowableBuffer<T> items = guard.value();
        items.push_back(move value);
    }

    public Option<T> pop() const {
        MutexGuard<GrowableBuffer<T>> guard = __items.lock();
        ref GrowableBuffer<T> items = guard.value();
        return items.pop_back();
    }

    public Option<T> peek() const where T: copyable(T) {
        MutexGuard<GrowableBuffer<T>> guard = __items.lock();
        ref GrowableBuffer<T> items = guard.value();
        return items.last();
    }

    public Option<R> with_top<R>(delegate (const ref T) => R body) const {
        MutexGuard<GrowableBuffer<T>> guard = __items.lock();
        ref GrowableBuffer<T> items = guard.value();
        if items.is_empty() { return None; }
        const isize last = items.length() - 1;
        T* data = null;
        // SAFETY: the buffer storage is live and `last` is in bounds.
        unsafe { data = items.__raw_data(); }
        // SAFETY: the lock held by `guard` keeps slot `last` alive during the call.
        unsafe { return Some(body(*(data + last))); }
    }

    public isize length() const {
        MutexGuard<GrowableBuffer<T>> guard = __items.lock();
        ref GrowableBuffer<T> items = guard.value();
        return items.length();
    }

    public bool is_empty() const {
        MutexGuard<GrowableBuffer<T>> guard = __items.lock();
        ref GrowableBuffer<T> items = guard.value();
        return items.is_empty();
    }

    public void clear() const {
        MutexGuard<GrowableBuffer<T>> guard = __items.lock();
        ref GrowableBuffer<T> items = guard.value();
        items.clear();
    }
}

public shared class ConcurrentMap<K, V>
where K: movable(K) & sendable(K) & IEqual & IHash & (is_value(K) | is_reference(K)),
      V: movable(V) & sendable(V) & (is_value(V) | is_reference(V)) {
private:
    Mutex<__ConcurrentTable<K, V> >* __shards;
    isize __shard_count;
    isize __shard_mask;
    ulong __seed;

    private MutexGuard<__ConcurrentTable<K, V>> __lock_shard(isize index) const {
        Mutex<__ConcurrentTable<K, V> >* shard = null;
        // SAFETY: index is a valid shard index and the shard block is live.
        unsafe { shard = __shards + index; }
        // SAFETY: shard points to a constructed Mutex owned by this map.
        unsafe { return shard->lock(); }
    }

    private ulong __hash_key(const ref K key) const {
        Hasher hasher = Hasher.with_seed(__seed);
        key.hash(hasher);
        return hasher.finish();
    }

    private ulong __stored_hash(ulong hash) const {
        if hash == 0ul { return 1ul; }
        return hash;
    }

    private isize __shard_index(ulong raw_hash) const {
        return ((raw_hash >> 32ul) & ((__shard_count as ulong) - 1ul)) as isize;
    }

    private void __init_shards(isize shards, ulong seed_value) {
        if shards < 1 or (shards & (shards - 1)) != 0 {
            throw InvalidOperationError();
        }
        __seed = seed_value;
        Mutex<__ConcurrentTable<K, V> >* block = null;
        // SAFETY: raw storage for shards mutex cells; each is constructed below.
        unsafe { block = alloc_object_array<Mutex<__ConcurrentTable<K, V>>>(shards); }
        if block == null { throw OutOfMemoryError(); }
        isize i = 0;
        try {
            while i < shards {
                __ConcurrentTable<K, V> table = __ConcurrentTable<K, V>();
                Mutex<__ConcurrentTable<K, V>> cell =
                    Mutex<__ConcurrentTable<K, V>>(move table);
                // SAFETY: block slot i is uninitialized raw storage.
                unsafe { construct_at<Mutex<__ConcurrentTable<K, V>>>(block + i, move cell); }
                i += 1;
            }
        } catch (Error e) {
            // SAFETY: constructed cells only hold empty tables; release raw block.
            unsafe { free_object_array<Mutex<__ConcurrentTable<K, V>>>(block, shards); }
            throw;
        } catch (Exception e) {
            // SAFETY: constructed cells only hold empty tables; release raw block.
            unsafe { free_object_array<Mutex<__ConcurrentTable<K, V>>>(block, shards); }
            throw;
        }
        __shards = block;
        __shard_count = shards;
        __shard_mask = shards - 1;
    }

    private ConcurrentMap(isize shards, ulong seed_value) {
        __shards = null;
        __shard_count = 0;
        __shard_mask = 0;
        __seed = seed_value;
        __init_shards(shards, seed_value);
    }

public:
    public ConcurrentMap() {
        __shards = null;
        __shard_count = 0;
        __shard_mask = 0;
        __seed = 0ul;
        __init_shards(__default_shards(), random_seed());
    }

    public static ConcurrentMap<K, V> with_shards(isize shards) {
        if shards < 1 or (shards & (shards - 1)) != 0 {
            throw InvalidOperationError();
        }
        return new ConcurrentMap<K, V>(shards, random_seed());
    }

    public static ConcurrentMap<K, V> with_seed(ulong seed) {
        return new ConcurrentMap<K, V>(__default_shards(), seed);
    }

    public isize length() const {
        isize total = 0;
        isize i = 0;
        while i < __shard_count {
            MutexGuard<__ConcurrentTable<K, V>> guard = __lock_shard(i);
            ref __ConcurrentTable<K, V> table = guard.value();
            total += table.length();
            i += 1;
        }
        return total;
    }

    public bool is_empty() const {
        isize i = 0;
        while i < __shard_count {
            MutexGuard<__ConcurrentTable<K, V>> guard = __lock_shard(i);
            ref __ConcurrentTable<K, V> table = guard.value();
            if not table.is_empty() { return false; }
            i += 1;
        }
        return true;
    }

    public Option<V> insert(K key, V value) const {
        const ulong raw = __hash_key(key);
        const ulong stored = __stored_hash(raw);
        const isize shard = __shard_index(raw);
        MutexGuard<__ConcurrentTable<K, V>> guard = __lock_shard(shard);
        ref __ConcurrentTable<K, V> table = guard.value();
        return table.__insert(move key, move value, stored);
    }

    public bool insert_new(K key, V value) const {
        const ulong raw = __hash_key(key);
        const ulong stored = __stored_hash(raw);
        const isize shard = __shard_index(raw);
        MutexGuard<__ConcurrentTable<K, V>> guard = __lock_shard(shard);
        ref __ConcurrentTable<K, V> table = guard.value();
        return table.__insert_new(move key, move value, stored);
    }

    public bool get_or_insert(K key, delegate () => V factory) const {
        const ulong raw = __hash_key(key);
        const ulong stored = __stored_hash(raw);
        const isize shard = __shard_index(raw);
        MutexGuard<__ConcurrentTable<K, V>> guard = __lock_shard(shard);
        ref __ConcurrentTable<K, V> table = guard.value();
        return table.__get_or_insert(move key, factory, stored);
    }

    public Option<V> remove(K key) const {
        const ulong raw = __hash_key(key);
        const ulong stored = __stored_hash(raw);
        const isize shard = __shard_index(raw);
        MutexGuard<__ConcurrentTable<K, V>> guard = __lock_shard(shard);
        ref __ConcurrentTable<K, V> table = guard.value();
        return table.__remove(key, stored);
    }

    public Option<V> get(K key) const where V: copyable(V) {
        const ulong raw = __hash_key(key);
        const ulong stored = __stored_hash(raw);
        const isize shard = __shard_index(raw);
        MutexGuard<__ConcurrentTable<K, V>> guard = __lock_shard(shard);
        ref __ConcurrentTable<K, V> table = guard.value();
        return table.__get(key, stored);
    }

    public bool contains_key(K key) const {
        const ulong raw = __hash_key(key);
        const ulong stored = __stored_hash(raw);
        const isize shard = __shard_index(raw);
        MutexGuard<__ConcurrentTable<K, V>> guard = __lock_shard(shard);
        ref __ConcurrentTable<K, V> table = guard.value();
        return table.__contains(key, stored);
    }

    public Option<R> with<R>(K key, delegate (const ref V) => R body) const {
        const ulong raw = __hash_key(key);
        const ulong stored = __stored_hash(raw);
        const isize shard = __shard_index(raw);
        MutexGuard<__ConcurrentTable<K, V>> guard = __lock_shard(shard);
        ref __ConcurrentTable<K, V> table = guard.value();
        return table.__with(key, stored, body);
    }

    public void clear() const {
        isize i = 0;
        while i < __shard_count {
            MutexGuard<__ConcurrentTable<K, V>> guard = __lock_shard(i);
            ref __ConcurrentTable<K, V> table = guard.value();
            table.__clear();
            i += 1;
        }
    }

    public void for_each(delegate (const ref K, const ref V) => void body) const {
        isize i = 0;
        while i < __shard_count {
            MutexGuard<__ConcurrentTable<K, V>> guard = __lock_shard(i);
            ref __ConcurrentTable<K, V> table = guard.value();
            table.__for_each(body);
            i += 1;
        }
    }

    public void __for_each_key(delegate (const ref K) => void body) const {
        isize i = 0;
        while i < __shard_count {
            MutexGuard<__ConcurrentTable<K, V>> guard = __lock_shard(i);
            ref __ConcurrentTable<K, V> table = guard.value();
            table.__for_each_key(body);
            i += 1;
        }
    }

    public ~ConcurrentMap() {
        if __shards != null {
            isize i = 0;
            while i < __shard_count {
                MutexGuard<__ConcurrentTable<K, V>> guard = __lock_shard(i);
                ref __ConcurrentTable<K, V> table = guard.value();
                table.__release();
                i += 1;
            }
            // SAFETY: shard tables were released; the raw mutex block is freed once.
            unsafe { free_object_array<Mutex<__ConcurrentTable<K, V>>>(__shards, __shard_count); }
        }
        __shards = null;
        __shard_count = 0;
        __shard_mask = 0;
    }
}

public shared class ConcurrentSet<K>
where K: movable(K) & sendable(K) & IEqual & IHash & (is_value(K) | is_reference(K)) {
private:
    ConcurrentMap<K, Void> __map;

    private ConcurrentSet(ConcurrentMap<K, Void> map_value) {
        __map = move map_value;
    }

public:
    public ConcurrentSet() {
        __map = new ConcurrentMap<K, Void>();
    }

    public static ConcurrentSet<K> with_shards(isize shards) {
        ConcurrentMap<K, Void> map = ConcurrentMap<K, Void>.with_shards(shards);
        return new ConcurrentSet<K>(move map);
    }

    public static ConcurrentSet<K> with_seed(ulong seed) {
        ConcurrentMap<K, Void> map = ConcurrentMap<K, Void>.with_seed(seed);
        return new ConcurrentSet<K>(move map);
    }

    public bool insert(K key) const {
        return __map.insert_new(move key, Void());
    }

    public bool remove(K key) const {
        return __map.remove(move key).is_some();
    }

    public bool contains(K key) const {
        return __map.contains_key(move key);
    }

    public isize length() const {
        return __map.length();
    }

    public bool is_empty() const {
        return __map.is_empty();
    }

    public void clear() const {
        __map.clear();
    }

    public void for_each(delegate (const ref K) => void body) const {
        __map.__for_each_key(body);
    }
}
