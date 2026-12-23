// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.hash;
use std.interfaces;
use std.random;
use std.mem;
use std.cursors;
use std.borrow;

// std.hash_map — open-addressed key/value map with class-handle semantics.
//
// See spec/lib_spec/hash-map-api.md. Keys satisfy IEqual + IHash. The table is a flat
// open-addressed slot array (power-of-two capacity, linear probing, max load 3/4); each
// slot stores its keyed 64-bit hash and deletion uses backward shift (no tombstones).
// Rehash moves live slots by their stored hash without calling user hash code.

public struct Entry<K, V> {
public:
    public K key;
    public V value;

    public Entry(K key_value, V value_value) {
        this.key = move key_value;
        this.value = move value_value;
    }
}

public class HashMapState<K, V> : IBorrowManaged
where K: movable(K) & IEqual & IHash, V: movable(V) {
private:
    isize cap;
    isize len;
    K* keys;
    V* values;
    ulong* hashes;  // 0 = empty; stored hash maps 0 -> 1
    ulong seed;
    isize read_borrows;
    isize mut_borrows;

    private void __check_mutation() const {
        if read_borrows > 0 or mut_borrows > 0 { throw BorrowConflictError(); }
    }

    // Shared borrow count for read cursors. Interior mutation keeps keys()/values()
    // const-entry compatible.
    public void __acquire_read() const {
        if mut_borrows > 0 { throw BorrowConflictError(); }
        // SAFETY: interior borrow counter on a live state object.
        unsafe {
            isize* p = (&read_borrows) as isize*;
            *p += 1;
        }
    }

    public void __retain_read_copy() const {
        // SAFETY: interior borrow counter on a live state object.
        unsafe {
            isize* p = (&read_borrows) as isize*;
            *p += 1;
        }
    }

    public void __release_read() const {
        if read_borrows <= 0 { throw BorrowConflictError(); }
        // SAFETY: interior borrow counter on a live state object.
        unsafe {
            isize* p = (&read_borrows) as isize*;
            *p -= 1;
        }
    }

    public void __acquire_mut() const {
        if read_borrows > 0 or mut_borrows > 0 { throw BorrowConflictError(); }
        // SAFETY: interior borrow counter on a live state object.
        unsafe {
            isize* p = (&mut_borrows) as isize*;
            *p += 1;
        }
    }

    public void __retain_mut_copy() const {
        // SAFETY: interior borrow counter on a live state object.
        unsafe {
            isize* p = (&mut_borrows) as isize*;
            *p += 1;
        }
    }

    public void __release_mut() const {
        if mut_borrows <= 0 { throw BorrowConflictError(); }
        // SAFETY: interior borrow counter on a live state object.
        unsafe {
            isize* p = (&mut_borrows) as isize*;
            *p -= 1;
        }
    }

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
        // Callers also grow on the load threshold while len + 1 <= cap; in that case the
        // table must still double so insertion never reaches a full table.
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

    // Destroys any live slots already installed in a freshly allocated table and frees
    // its blocks; used by rehash/clone failure paths.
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

    // Rebuilds the table at new_cap slots by moving entries according to their stored
    // hash. Does not call key.hash/equals. Basic guarantee on throwing element moves.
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
                        // SAFETY: slot in [0, new_cap) and new_hashes initialized.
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
        // SAFETY: all live old entries were moved into the fresh table; destroy the
        // moved-from old slots before releasing the old blocks.
        if cap > 0 and hashes != null {
            // SAFETY: i < cap and every nonzero hash marks a constructed old slot.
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

    private ulong __stored_hash(ulong hash) const {
        if hash == 0ul { return 1ul; }
        return hash;
    }

    private ulong __hash_key(const ref K key) const {
        Hasher hasher = Hasher.with_seed(seed);
        key.hash(hasher);
        return hasher.finish();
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

    // Removes the hole at `hole` by shifting later probe-chain entries backward.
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
    public HashMapState(ulong seed_value) {
        cap = 0;
        len = 0;
        keys = null;
        values = null;
        hashes = null;
        seed = seed_value;
        read_borrows = 0;
        mut_borrows = 0;
    }

    public ~HashMapState() {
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

    public isize length() const { return len; }
    public bool is_empty() const { return len == 0; }

    public Option<V> get(const ref K key) const where V: copyable(V) {
        if cap <= 0 { return None; }
        const ulong stored = __stored_hash(__hash_key(key));
        const isize slot = __find_slot(key, stored);
        if slot < 0 { return None; }
        // SAFETY: a found slot is live and holds a constructed value.
        unsafe { return Some(values[slot]); }
    }

    public bool contains_key(const ref K key) const {
        if cap <= 0 { return false; }
        const ulong stored = __stored_hash(__hash_key(key));
        return __find_slot(key, stored) >= 0;
    }

    public const ref V __at(const ref K key) const {
        if cap <= 0 { throw KeyError(); }
        const ulong stored = __stored_hash(__hash_key(key));
        const isize slot = __find_slot(key, stored);
        if slot < 0 { throw KeyError(); }
        // SAFETY: slot is live and holds a constructed value.
        unsafe { return values[slot]; }
    }

    public ref V __at_mut(const ref K key) {
        if cap <= 0 { throw KeyError(); }
        const ulong stored = __stored_hash(__hash_key(key));
        const isize slot = __find_slot(key, stored);
        if slot < 0 { throw KeyError(); }
        // SAFETY: slot is live and holds a constructed value.
        unsafe { return values[slot]; }
    }

    /// # Safety
    /// The caller must guarantee the key exists in the table.
    public unsafe ref V __at_unchecked(const ref K key) {
        const ulong stored = __stored_hash(__hash_key(key));
        const isize slot = __find_slot(key, stored);
        // SAFETY: the caller guarantees `slot >= 0` and the slot is live.
        unsafe { return values[slot]; }
    }

    public Option<V> insert(K key, V value) {
        __check_mutation();
        const ulong stored = __stored_hash(__hash_key(key));
        const isize found = __find_slot(key, stored);
        if found >= 0 {
            // SAFETY: found is a live slot; move the old value out and assign the new one.
            Option<V> previous = unsafe { Some(move *(values + found)) };
            // SAFETY: the slot remains constructed; move-assign the new value.
            unsafe { values[found] = move value; }
            return move previous;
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

    public Option<V> remove(const ref K key) {
        __check_mutation();
        if cap <= 0 { return None; }
        const ulong stored = __stored_hash(__hash_key(key));
        const isize slot = __find_slot(key, stored);
        if slot < 0 { return None; }
        // SAFETY: slot is live; move the value out then destroy both objects.
        Option<V> removed = unsafe { Some(move *(values + slot)) };
        // SAFETY: key/value slot was constructed and is now moved-from/destroyed.
        unsafe {
            destroy_at<K>(keys + slot);
            destroy_at<V>(values + slot);
        }
        // Decrement before shifting: a throwing element move during backward shift must
        // still leave length equal to the number of live slots.
        len -= 1;
        __backward_shift(slot);
        return move removed;
    }

    public void clear() {
        __check_mutation();
        __destroy_all_entries();
    }

    public HashMapState<K, V> clone() const where K: copyable(K), V: copyable(V) {
        HashMapState<K, V> result = new HashMapState<K, V>(seed);
        if cap <= 0 { return move result; }
        K* new_keys = null;
        V* new_values = null;
        ulong* new_hashes = null;
        try {
            new_keys = __alloc_keys(cap);
            new_values = __alloc_values(cap);
            new_hashes = __alloc_hashes(cap);
        } catch (Error e) {
            __cleanup_new_table(new_keys, new_values, new_hashes, cap);
            throw;
        } catch (Exception e) {
            __cleanup_new_table(new_keys, new_values, new_hashes, cap);
            throw;
        }
        result.keys = new_keys;
        result.values = new_values;
        result.hashes = new_hashes;
        result.cap = cap;
        isize i = 0;
        while i < cap {
            ulong h = 0ul;
            // SAFETY: i < cap; hashes[i] initialized.
            unsafe { h = hashes[i]; }
            if h != 0ul {
                // SAFETY: live slot i is constructed; raw slot i in result is free.
                unsafe { construct_at<K>(new_keys + i, *(keys + i)); }
                try {
                    // SAFETY: result value slot i is raw; source value is constructed.
                    unsafe { construct_at<V>(new_values + i, *(values + i)); }
                } catch (Error e) {
                    // SAFETY: key copy was constructed at result slot i; destroy it.
                    unsafe { destroy_at<K>(new_keys + i); }
                    throw;
                } catch (Exception e) {
                    // SAFETY: key copy was constructed at result slot i; destroy it.
                    unsafe { destroy_at<K>(new_keys + i); }
                    throw;
                }
                // SAFETY: both copies constructed; publish the slot hash.
                unsafe { new_hashes[i] = h; }
            }
            i += 1;
        }
        result.len = len;
        return move result;
    }

    public isize __slot_count() const { return cap; }

    public bool __slot_live(isize index) const {
        if index < 0 or index >= cap { return false; }
        // SAFETY: index is within the allocated hash array.
        unsafe { return hashes[index] != 0ul; }
    }

    /// # Safety
    /// index must be a live slot and structural mutation must be blocked by a guard.
    public unsafe K* __key_slot(isize index) const {
        // SAFETY: the caller guarantees index is a live slot.
        unsafe { return keys + index; }
    }

    /// # Safety
    /// index must be a live slot and structural mutation must be blocked by a guard.
    public unsafe V* __value_slot(isize index) const {
        // SAFETY: the caller guarantees index is a live slot.
        unsafe { return values + index; }
    }
}

// Scoped borrowed guard for HashMap.
public struct HashMapBorrowGuard<K, V> where K: movable(K) & IEqual & IHash, V: movable(V) {
private:
    HashMapState<K, V> state;
    bool write;

public:
    public HashMapBorrowGuard(HashMapState<K, V> state_value, bool write_value) {
        if write_value { state_value.__acquire_mut(); }
        else { state_value.__acquire_read(); }
        this.state = move state_value;
        this.write = write_value;
    }

    public HashMapBorrowGuard(const ref HashMapBorrowGuard<K, V> other) {
        state = other.state;
        write = other.write;
        if state != null {
            if write { state.__retain_mut_copy(); }
            else { state.__retain_read_copy(); }
        }
    }

    public HashMapBorrowGuard(move HashMapBorrowGuard<K, V> other) {
        state = other.state;
        write = other.write;
        other.state = null;
        other.write = false;
    }

    public void operator=(const ref HashMapBorrowGuard<K, V> other) {
        if state != null {
            if write { state.__release_mut(); }
            else { state.__release_read(); }
        }
        state = other.state;
        write = other.write;
        if state != null {
            if write { state.__retain_mut_copy(); }
            else { state.__retain_read_copy(); }
        }
    }

    public void operator=(move HashMapBorrowGuard<K, V> other) {
        if state != null {
            if write { state.__release_mut(); }
            else { state.__release_read(); }
        }
        state = other.state;
        write = other.write;
        other.state = null;
        other.write = false;
    }

    public ~HashMapBorrowGuard() {
        if state != null {
            if write { state.__release_mut(); }
            else { state.__release_read(); }
        }
    }
}

// Read-only borrowed key cursor. Copying/moving/destroying maintains the guard through
// the derived member operations on `guard` and the shared state handle.
public struct HashMapKeysCursor<K, V> : IConstRefCursor<K>
where K: movable(K) & IEqual & IHash, V: movable(V) {
private:
    HashMapState<K, V> state;
    HashMapBorrowGuard<K, V> guard;
    isize scan;
    K* cur_ptr;

public:
    public HashMapKeysCursor(HashMapState<K, V> state_value) {
        this.state = state_value;
        this.guard = HashMapBorrowGuard<K, V>(state_value, false);
        this.scan = 0;
        this.cur_ptr = null;
    }

    public bool next() {
        if state == null { return false; }
        const isize count = state.__slot_count();
        isize i = scan;
        while i < count {
            if state.__slot_live(i) {
                scan = i + 1;
                // SAFETY: i is a live slot and the read guard blocks structural edits.
                unsafe { cur_ptr = state.__key_slot(i); }
                return true;
            }
            i += 1;
        }
        scan = i;
        cur_ptr = null;
        return false;
    }

    public const ref K current() {
        if state == null or cur_ptr == null { throw IndexError(); }
        // SAFETY: cur_ptr was set by next() to a live key slot.
        unsafe { return cur_ptr[0]; }
    }
}

// Read-only borrowed value cursor.
public struct HashMapValuesCursor<K, V> : IConstRefCursor<V>
where K: movable(K) & IEqual & IHash, V: movable(V) {
private:
    HashMapState<K, V> state;
    HashMapBorrowGuard<K, V> guard;
    isize scan;
    V* cur_ptr;

public:
    public HashMapValuesCursor(HashMapState<K, V> state_value) {
        this.state = state_value;
        this.guard = HashMapBorrowGuard<K, V>(state_value, false);
        this.scan = 0;
        this.cur_ptr = null;
    }

    public bool next() {
        if state == null { return false; }
        const isize count = state.__slot_count();
        isize i = scan;
        while i < count {
            if state.__slot_live(i) {
                scan = i + 1;
                // SAFETY: i is a live slot and the read guard blocks structural edits.
                unsafe { cur_ptr = state.__value_slot(i); }
                return true;
            }
            i += 1;
        }
        scan = i;
        cur_ptr = null;
        return false;
    }

    public const ref V current() {
        if state == null or cur_ptr == null { throw IndexError(); }
        // SAFETY: cur_ptr was set by next() to a live value slot.
        unsafe { return cur_ptr[0]; }
    }
}

// Copying entry cursor over (key, value) copies. The copyability requirement is checked
// where entries() is called (and when next() is instantiated); the cursor type itself
// only requires movable keys/values so it can appear in a generic map method signature.
// It exposes the cursor-style `Option<Entry<K,V>> next()` method (not ICursor, so a
// move-only map value does not force the copy path at type instantiation).
public struct HashMapEntriesCursor<K, V>
where K: movable(K) & IEqual & IHash, V: movable(V) {
private:
    HashMapState<K, V> state;
    HashMapBorrowGuard<K, V> guard;
    isize scan;

public:
    public HashMapEntriesCursor(HashMapState<K, V> state_value) {
        this.state = state_value;
        this.guard = HashMapBorrowGuard<K, V>(state_value, false);
        this.scan = 0;
    }

    public Option<Entry<K, V>> next() where K: copyable(K), V: copyable(V) {
        if state == null { return None; }
        const isize count = state.__slot_count();
        isize i = scan;
        while i < count {
            if state.__slot_live(i) {
                scan = i + 1;
                // SAFETY: i is a live slot selected by __slot_live under a read guard.
                K key_copy = unsafe { *(state.__key_slot(i)) };
                // SAFETY: i is a live slot selected by __slot_live under a read guard.
                V value_copy = unsafe { *(state.__value_slot(i)) };
                return Some(Entry<K, V>(move key_copy, move value_copy));
            }
            i += 1;
        }
        scan = i;
        return None;
    }
}

public class HashMap<K, V> : IBorrowGuarded<HashMapBorrowGuard<K, V>>
where K: movable(K) & IEqual & IHash, V: movable(V) {
private:
    HashMapState<K, V> state;

    private HashMap(HashMapState<K, V> state_value) {
        this.state = move state_value;
    }

public:
    public HashMapBorrowGuard<K, V> acquire_read() const {
        return HashMapBorrowGuard<K, V>(state, false);
    }

    public HashMapBorrowGuard<K, V> acquire_write() {
        return HashMapBorrowGuard<K, V>(state, true);
    }

    // Default seed comes from OS entropy; a fresh table allocates slots on first insert.
    public HashMap() {
        this.state = new HashMapState<K, V>(random_seed());
    }

    // Deterministic entry point for tests/reproduction. Fixed seeds do not defend
    // against HashDoS on untrusted keys.
    public static HashMap<K, V> with_seed(ulong seed) {
        HashMapState<K, V> st = new HashMapState<K, V>(seed);
        HashMap<K, V> result = new HashMap<K, V>(move st);
        return move result;
    }

    public isize length() const { return state.length(); }
    public bool is_empty() const { return state.is_empty(); }
    public void clear() { state.clear(); }

    public Option<V> insert(K key, V value) {
        return state.insert(move key, move value);
    }

    public Option<V> remove(K key) {
        return state.remove(key);
    }

    public bool contains_key(K key) const {
        return state.contains_key(key);
    }

    public Option<V> get(K key) const where V: copyable(V) {
        return state.get(key);
    }

    public ref V operator[](K key) {
        return state.__at_mut(key);
    }

    public const ref V operator[](K key) const {
        return state.__at(key);
    }

    /// # Safety
    /// The caller must guarantee the key exists in the map.
    public unsafe ref V at(K key) {
        // SAFETY: the caller guarantees the key exists.
        unsafe { return state.__at_unchecked(key); }
    }

    public HashMap<K, V> clone() const where K: copyable(K), V: copyable(V) {
        HashMapState<K, V> copied = state.clone();
        return new HashMap<K, V>(move copied);
    }

    public HashMapKeysCursor<K, V> keys() const {
        return HashMapKeysCursor<K, V>(state);
    }

    public HashMapValuesCursor<K, V> values() const {
        return HashMapValuesCursor<K, V>(state);
    }

    public HashMapEntriesCursor<K, V> entries() const
        where K: copyable(K), V: copyable(V) {
        return HashMapEntriesCursor<K, V>(state);
    }
}
