unit vector_to_array_nodefault;

use std.vector;

struct NoDef {
    int v;
    NoDef(int x) { v = x; }
}

int main() {
    Vector<NoDef> v = Vector<NoDef>();
    v.push_back(NoDef(1));
    NoDef[] arr = v.to_array();
    return arr.length as int;
}
