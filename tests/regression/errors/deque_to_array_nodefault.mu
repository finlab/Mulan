unit deque_to_array_nodefault;

use std.deque;

struct NoDef {
    int v;
    NoDef(int x) { v = x; }
}

int main() {
    Deque<NoDef> d = new Deque<NoDef>();
    d.push_back(NoDef(1));
    NoDef[] arr = d.to_array();
    return arr.length as int;
}
