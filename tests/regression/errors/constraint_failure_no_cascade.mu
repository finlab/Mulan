unit constraint_failure_no_cascade;

// A failed type-argument constraint is reported once per mention; the poisoned
// instantiation is not lowered, so std.vector/std.mem internals stay silent.
use std.vector;

int main() {
    Vector<Elements<int>> v = Vector<Elements<int>>();
    return 0;
}
