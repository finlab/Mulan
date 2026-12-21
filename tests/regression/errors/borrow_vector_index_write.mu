unit borrow_vector_index_write;

use std.vector;

int main() {
    Vector<int> v = [1, 2, 3];
    const ref int y = v[0];
    v[0] = 42;
    return y;
}
