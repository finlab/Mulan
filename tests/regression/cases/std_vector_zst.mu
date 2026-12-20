unit std_vector_zst;

use cstd.stdio;
use std.vector;

struct Empty { }

int main() {
    Vector<Empty> v = new Vector<Empty>();
    for i in 0..10 {
        v.push_back(Empty());
    }
    if v.length() != 10 { return 1; }
    v.insert_at(3, Empty());
    if v.length() != 11 { return 2; }
    v.remove_at(0);
    v.retain(lambda (const ref Empty x) => true);
    if v.length() != 10 { return 3; }
    Vector<Empty> tail = v.split_off(5);
    if v.length() != 5 or tail.length() != 5 { return 4; }
    Vector<Empty> copy = tail.clone();
    if copy.length() != 5 or copy.capacity() != 5 { return 5; }
    v.clear();
    tail.truncate(2);
    if v.length() != 0 or tail.length() != 2 { return 6; }
    // SAFETY: test driver writes to stdout through C stdio.
    unsafe { puts(c"std vector zst ok"); }
    return 0;
}
