unit cursor_to_array_constraints;

use std.cursors;
use std.vector;

nocopy struct O {
    int v;
    O(int x) { v = x; }
    O(move O other) { v = other.v; other.v = -1; }
    ~O() {}
    void operator=(move O other) { v = other.v; other.v = -1; }
}

struct NoDef {
    int v;
    NoDef(int x) { v = x; }
}

struct Source : ICursor<NoDef> {
    int at;
    public Option<NoDef> next() {
        if at > 0 { return None; }
        at += 1;
        return Some(NoDef(1));
    }
}

int main() {
    Source source = {};
    NoDef[] arr = source.to_array();
    Vector<O> v = Vector<O>();
    O[] borrowed = v.items().to_array();
    return arr.length as int + borrowed.length as int;
}
