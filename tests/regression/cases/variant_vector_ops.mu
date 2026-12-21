unit variant_vector_ops;

use cstd.stdio;
use std.string;
use std.vector;

// Runtime-indexed slots of a variant element type must move without being mistaken for a
// self-move (place_key collapses dynamic indices to the base local).
int main() {
    Vector<Option<String>> v = Vector<Option<String>>();
    Option<String> a = Some("aaa");
    Option<String> b = Some("bbb");
    Option<String> c = Some("ccc");
    v.push_back(move a);
    v.push_back(move b);
    v.push_back(move c);
    Option<String> d = Some("ddd");
    v.insert_at(1, move d);
    Option<String> removed = v.remove_at(2);
    Option<String> swapped = v.swap_remove_at(0);
    Option<String> head = v[0];
    Option<String> tail = v[1];
    // SAFETY: probe driver reads live Strings through C stdio.
    unsafe {
        printf(c"removed=%s swapped=%s head=%s tail=%s\n", removed.unwrap().cstr(),
               swapped.unwrap().cstr(), head.unwrap().cstr(), tail.unwrap().cstr());
    }
    return 0;
}
