unit moveonly_vector_from_elements;

// The implicit Vector(Elements<T>) constructor copies elements, so a move-only element
// type is rejected at the conversion site with the unmet constraint instead of a
// copy error inside std.vector.
use std.vector;

nocopy struct O {
    int v;
    O() { v = 0; }
    O(int x) { v = x; }
    O(move O other) { v = other.v; other.v = -1; }
    ~O() { }
    void operator=(move O other) { v = other.v; other.v = -1; }
}

int main() {
    O[2] a = [];
    a[0] = O(1);
    a[1] = O(2);
    Vector<O> v = a;
    return 0;
}
