unit borrow_vector_index_write_once;

use std.vector;

// Each conflicting write through operator[] reports E_BORROW_ROOT_MOVED once, not twice
// (the receiver check and the place check must not both diagnose the same statement).
int main() {
    Vector<int> v = [1, 2, 3];
    const ref int y = v[0];
    v[0] = 42;
    v[0] += 1;
    return y;
}
