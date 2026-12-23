unit deque_state_private;

use std.deque;

int main() {
    DequeState<int> state = DequeState<int>(2);
    state.read_borrows = 100;
    return 0;
}
