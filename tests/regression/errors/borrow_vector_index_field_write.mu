unit borrow_vector_index_field_write;

use std.vector;

struct S { int x; }

int main() {
    Vector<S> v = Vector<S>();
    v.push_back(S(x = 1));
    const ref int y = v[0].x;
    v[0].x = 42;
    return y;
}
