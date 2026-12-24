// std_hash_map_core — HashMap<K,V> API, growth/removal, cursors, guards, and error paths.
unit std_hash_map_core;

use cstd.stdio;
use std.hash;
use std.hash_map;
use std.interfaces;
use std.string;

struct Point : IEqual, IHash {
    int x;
    int y;

    public Point(int x_value, int y_value) {
        x = x_value;
        y = y_value;
    }

    public bool equals(const ref Point other) const {
        return x == other.x and y == other.y;
    }

    public void hash(ref Hasher state) const {
        state.write_int(x);
        state.write_int(y);
    }
}

enum Color { Red, Green, Blue }

// Constant-hash key forces every entry into one probe cluster.
struct Collider : IEqual, IHash {
    int id;

    public Collider(int value) { id = value; }

    public bool equals(const ref Collider other) const { return id == other.id; }

    public void hash(ref Hasher state) const { state.write_int(0); }
}

nocopy struct MoveOnly {
    int v;

    public MoveOnly(int value) { v = value; }
}

int const_lookup(const ref HashMap<int, int> m, int key) {
    return m[key];
}

int main() {
    // Basic insert/overwrite/get/contains/remove.
    HashMap<int, int> m = HashMap<int, int>.with_seed(123ul);
    m.insert(1, 10);
    m.insert(2, 20);
    if m.length() != 2 or m.is_empty() { return 1; }
    if m[1] != 10 or const_lookup(m, 2) != 20 { return 2; }
    if m.get(2).unwrap() != 20 or m.get(3).is_some() { return 3; }
    if not m.contains_key(1) or m.contains_key(3) { return 4; }
    Option<int> old = m.insert(2, 22);
    if old.is_none() or old.unwrap() != 20 or m[2] != 22 { return 5; }
    m[1] = 11;
    if m[1] != 11 { return 6; }
    m[1] += 4;
    if m[1] != 15 { return 44; }
    bool threw_missing_assign = false;
    try {
        m[99] = 1;
    } catch (KeyException e) {
        threw_missing_assign = true;
    }
    if not threw_missing_assign or m.length() != 2 { return 45; }
    m[1] = 11;
    Option<int> removed = m.remove(1);
    if removed.is_none() or removed.unwrap() != 11 or m.length() != 1 { return 7; }
    if m.remove(1).is_some() { return 8; }

    // Missing-key error path and unchecked at() success path.
    bool threw_key = false;
    try {
        int ignored = m[99];
        if ignored == 123456 { return 9; }
    } catch (KeyException e) {
        threw_key = true;
    }
    if not threw_key { return 10; }
    // SAFETY: key 2 is present in the map.
    unsafe {
        m.at(2) = 23;
    }
    if m[2] != 23 { return 11; }

    // Growth/rehash across several capacities; query all, delete all.
    HashMap<int, int> g = HashMap<int, int>.with_seed(99ul);
    for i in 0..300 {
        g.insert(i, i * 3);
    }
    if g.length() != 300 { return 12; }
    for i in 0..300 {
        Option<int> got = g.get(i);
        if got.is_none() or got.unwrap() != i * 3 { return 13; }
    }
    for i in 0..300 {
        Option<int> r = g.remove(i);
        if r.is_none() or r.unwrap() != i * 3 { return 14; }
    }
    if not g.is_empty() { return 15; }

    // Collision/backward-shift cycles after delete and reinsert.
    HashMap<int, int> c = HashMap<int, int>.with_seed(1ul);
    for round in 0..4 {
        for i in 0..64 { c.insert(i, i + round); }
        for i in 0..32 {
            Option<int> r = c.remove(i);
            if r.is_none() or r.unwrap() != i + round { return 16; }
        }
        for i in 32..64 {
            if c[i] != i + round or not c.contains_key(i) { return 17; }
        }
        for i in 32..64 { c.remove(i); }
        if c.length() != 0 { return 18; }
    }
    c.insert(5, 50);
    c.insert(6, 60);
    c.clear();
    if not c.is_empty() { return 19; }
    c.insert(7, 70);
    if c[7] != 70 { return 20; }

    // String keys, including a heap-backed substring with the same content.
    HashMap<String, int> sm = HashMap<String, int>.with_seed(7ul);
    String long_key = "0123456789abcdef0123456789abcdef";
    sm.insert(long_key, 5);
    sm.insert("short", 6);
    String copy_key = long_key.substr(0, 32);
    if sm[copy_key] != 5 or sm["short"] != 6 { return 21; }
    if sm.get("missing").is_some() or sm.contains_key("missing") { return 22; }
    if sm.remove("missing").is_some() { return 23; }

    // User struct key (explicit IEqual/IHash conformance).
    HashMap<Point, int> pm = HashMap<Point, int>.with_seed(3ul);
    pm.insert(Point(1, 2), 10);
    pm.insert(Point(1, 2), 11);
    if pm.length() != 1 or pm[Point(1, 2)] != 11 { return 24; }
    if not pm.contains_key(Point(1, 2)) or pm.contains_key(Point(2, 1)) { return 25; }
    if pm.remove(Point(1, 2)).unwrap() != 11 or pm.length() != 0 { return 26; }

    // Enum keys use intrinsic IEqual/IHash.
    HashMap<Color, int> cm = HashMap<Color, int>.with_seed(4ul);
    cm.insert(Color.Red, 1);
    cm.insert(Color.Blue, 3);
    if cm[Color.Red] != 1 or cm[Color.Blue] != 3 { return 27; }
    if cm.contains_key(Color.Green) { return 28; }

    // Move-only values: insert/remove/[] assignment work without copy.
    HashMap<int, MoveOnly> mm = HashMap<int, MoveOnly>.with_seed(5ul);
    mm.insert(1, MoveOnly(7));
    mm.insert(2, MoveOnly(8));
    if mm[1].v != 7 or mm[2].v != 8 { return 29; }
    Option<MoveOnly> moved = mm.remove(1);
    if moved.is_none() or (move moved).unwrap().v != 7 { return 30; }
    mm[2] = MoveOnly(9);
    if mm[2].v != 9 { return 31; }

    // Cursors: keys/values/entries, guard conflicts, storage outliving the handle.
    HashMap<int, int> em = HashMap<int, int>.with_seed(6ul);
    em.insert(1, 10);
    em.insert(2, 20);
    {
        HashMapEntriesCursor<int, int> ec = em.entries();
        int count = 0;
        while true {
            Option<Entry<int, int>> entry = ec.next();
            if entry.is_none() { break; }
            Entry<int, int> e = entry.unwrap();
            if e.value != e.key * 10 { return 32; }
            count += 1;
        }
        if count != 2 { return 33; }
        bool blocked_insert = false;
        try {
            em.insert(3, 30);
        } catch (BorrowConflictException e) {
            blocked_insert = true;
        }
        if not blocked_insert { return 34; }
    }
    em.insert(3, 30);
    if em.length() != 3 { return 35; }
    {
        int key_sum = 0;
        HashMapKeysCursor<int, int> kc = em.keys();
        while kc.next() { key_sum += kc.current(); }
        if key_sum != 6 { return 36; }
        int value_sum = 0;
        HashMapValuesCursor<int, int> vc = em.values();
        while vc.next() { value_sum += vc.current(); }
        if value_sum != 60 { return 37; }
        bool blocked_clear = false;
        try {
            em.clear();
        } catch (BorrowConflictException e) {
            blocked_clear = true;
        }
        if not blocked_clear { return 38; }
    }
    em.clear();
    if not em.is_empty() { return 39; }

    HashMap<int, int> keep = HashMap<int, int>.with_seed(8ul);
    keep.insert(4, 40);
    HashMapKeysCursor<int, int> kc = keep.keys();
    keep = null;
    int seen = 0;
    while kc.next() { seen += kc.current(); }
    if seen != 4 { return 40; }

    // Clone is independent and preserves contents.
    HashMap<String, int> base = HashMap<String, int>.with_seed(9ul);
    base.insert("x", 1);
    HashMap<String, int> copy = base.clone();
    copy.insert("y", 2);
    if base.length() != 1 or copy.length() != 2 or copy["y"] != 2 { return 41; }
    if base.contains_key("y") { return 42; }

    // Constant-hash keys form one long probe cluster; growth/deletion must still work.
    HashMap<Collider, int> colliders = HashMap<Collider, int>.with_seed(13ul);
    for i in 0..96 { colliders.insert(Collider(i), i * 2); }
    if colliders.length() != 96 { return 46; }
    for i in 0..96 {
        if colliders[Collider(i)] != i * 2 { return 47; }
    }
    for i in 0..96 {
        if (i % 2) == 0 {
            Option<int> removed_collider = colliders.remove(Collider(i));
            if removed_collider.is_none() or removed_collider.unwrap() != i * 2 {
                return 48;
            }
        }
    }
    for i in 0..96 {
        if (i % 2) == 0 {
            if colliders.contains_key(Collider(i)) { return 49; }
        } else {
            if not colliders.contains_key(Collider(i)) or
               colliders[Collider(i)] != i * 2 {
                return 50;
            }
        }
    }
    for i in 0..96 {
        if (i % 2) == 1 { colliders.remove(Collider(i)); }
    }
    if not colliders.is_empty() { return 51; }

    // Copying a cursor retains its read guard (and blocks structural edits).
    HashMap<int, int> gm = HashMap<int, int>.with_seed(12ul);
    gm.insert(1, 1);
    {
        HashMapKeysCursor<int, int> first = gm.keys();
        HashMapKeysCursor<int, int> second = first;
        bool blocked_copy = false;
        try {
            gm.insert(2, 2);
        } catch (BorrowConflictException e) {
            blocked_copy = true;
        }
        if not blocked_copy { return 44; }
    }
    gm.insert(2, 2);
    if gm.length() != 2 { return 45; }

    // Default constructor (OS entropy seed) works.
    HashMap<int, int> random_seeded = HashMap<int, int>();
    random_seeded.insert(5, 55);
    if random_seeded[5] != 55 { return 43; }

    // SAFETY: test driver writes to stdout through C stdio.
    unsafe { puts(c"std hash map core ok"); }
    return 0;
}
