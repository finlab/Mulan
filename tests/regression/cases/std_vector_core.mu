unit std_vector_core;

use cstd.stdio;
use std.vector;
use std.cursors;

int read_total(const ref Vector<int> v) {
    int total = 0;
    VectorItemsCursor<int> it = v.items();
    while it.next() {
        total += it.current();
    }
    return total;
}

int const_sum(const ref Vector<int> v) {
    int total = 0;
    for x in v {
        total += x;
    }
    return total;
}

int bump_refs(Vector<int> v) {
    int total = 0;
    for ref x in v {
        x += 1;
        total += x;
    }
    return total;
}

int main() {
    Vector<int> empty = [];
    if not empty.is_empty() or empty.pop_back().is_some() { return 1; }

    Vector<int> v = [1, 2, 3, 4];
    if v.length() != 4 or v.first().unwrap() != 1 or v.last().unwrap() != 4 { return 2; }
    if read_total(v) != 10 or const_sum(v) != 10 { return 3; }

    // Handle assignment shares storage; clone is independent.
    Vector<int> alias_vec = v;
    alias_vec[0] = 9;
    if v[0] != 9 { return 4; }
    Vector<int> independent = v.clone();
    independent[0] = 100;
    if v[0] != 9 or independent[0] != 100 { return 5; }

    // Mutation and growth.
    for i in 5..12 {
        v.push_back(i);
    }
    if v.length() != 11 or v[4] != 5 { return 6; }
    if v.pop_back().unwrap() != 11 or v.length() != 10 { return 7; }
    v.insert_at(2, 42);
    if v.length() != 11 or v[2] != 42 or v[3] != 3 { return 8; }
    if v.remove_at(2) != 42 or v.length() != 10 { return 9; }
    if v.swap_remove_at(0) != 9 or v.length() != 9 { return 10; }

    // Queries.
    Vector<int> q = [4, 2, 3, 2, 7];
    if q.index_of(2).unwrap() != 1 or q.last_index_of(2).unwrap() != 3 { return 11; }
    if q.index_of(99).is_some() or q.last_index_of(99).is_some() { return 12; }
    if not q.contains(3) or q.contains(99) { return 13; }
    if q.find(lambda (const ref int x) => x > 3).unwrap() != 4 { return 14; }
    if q.find(lambda (const ref int x) => x < 0).is_some() { return 15; }
    if not q.remove_value(3) or q.remove_value(3) { return 16; }
    q.retain(lambda (const ref int x) => x != 2);
    if q.length() != 2 or q[0] != 4 or q[1] != 7 { return 17; }

    // Capacity, split_off, truncate, clear.
    Vector<int> capped = Vector<int>.with_capacity(8);
    if capped.capacity() != 8 or capped.length() != 0 { return 18; }
    if not capped.try_reserve(16) { return 26; }
    if capped.capacity() < 16 { return 27; }
    if capped.try_reserve(1000000000000000000) { return 28; }
    if capped.capacity() < 16 { return 29; }
    capped.push_back(10);
    capped.push_back(20);
    capped.push_back(30);
    capped.shrink_to_fit();
    if capped.capacity() != 3 { return 19; }
    int[] arr = capped.to_array();
    if arr.length() != 3 or arr[2] != 30 { return 20; }
    Vector<int> tail = capped.split_off(1);
    if capped.length() != 1 or capped[0] != 10 or tail.length() != 2 or tail[0] != 20 { return 21; }
    tail.truncate(1);
    if tail.length() != 1 or tail[0] != 20 { return 22; }
    tail.clear();
    if not tail.is_empty() { return 23; }
    capped.clear();
    if not capped.is_empty() { return 24; }

    // for ref mutation.
    Vector<int> iter = [1, 2, 3];
    if bump_refs(iter) != 9 or iter[0] != 2 or iter[2] != 4 { return 25; }

    // SAFETY: test driver writes to stdout through C stdio.
    unsafe { puts(c"std vector core ok"); }
    return 0;
}
