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

int main() {
    Vector<O> v = Vector<O>();
    O[] borrowed = v.items().to_array();
    return 0;
}
