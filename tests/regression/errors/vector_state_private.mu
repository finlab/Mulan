unit vector_state_private;

use std.vector;

int main() {
    VectorState<int> state = VectorState<int>(2);
    state.read_borrows = 100;
    return 0;
}
