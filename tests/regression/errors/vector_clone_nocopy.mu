unit vector_clone_nocopy;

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
    v.push_back(O(1));
    Vector<O> copy = v.clone();
    return copy.length() as int;
}
