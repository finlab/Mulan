// std_hash_set_core — HashSet<K> set operations, cursor, clone, guard.
unit std_hash_set_core;

use cstd.stdio;
use std.hash_set;
use std.string;

int main() {
    HashSet<int> s = HashSet<int>.with_seed(7ul);
    if not s.insert(1) { return 1; }
    if s.insert(1) { return 2; }
    if not s.contains(1) or s.contains(2) { return 3; }
    s.insert(2);
    s.insert(3);
    if s.length() != 3 or s.is_empty() { return 4; }

    int sum = 0;
    {
        HashSetItemsCursor<int> c = s.items();
        while c.next() { sum += c.current(); }
        bool blocked = false;
        try {
            s.remove(1);
        } catch (BorrowConflictException e) {
            blocked = true;
        }
        if not blocked { return 5; }
    }
    if sum != 6 { return 6; }

    if not s.remove(1) or s.remove(1) { return 7; }
    if s.contains(1) or s.length() != 2 { return 8; }

    HashSet<int> copy = s.clone();
    copy.insert(9);
    if s.length() != 2 or copy.length() != 3 or s.contains(9) { return 9; }

    HashSet<String> names = HashSet<String>.with_seed(11ul);
    names.insert("alpha");
    names.insert("beta");
    if not names.contains("alpha") or names.contains("gamma") { return 10; }
    if not names.remove("beta") or names.contains("beta") { return 11; }

    s.clear();
    if not s.is_empty() { return 12; }
    s.insert(42);
    if not s.contains(42) { return 13; }

    HashSet<int> random_seeded = HashSet<int>();
    if random_seeded.is_empty() { random_seeded.insert(1); }
    if random_seeded.length() != 1 { return 14; }

    // SAFETY: test driver writes to stdout through C stdio.
    unsafe { puts(c"std hash set core ok"); }
    return 0;
}
