unit stack_for_in_no_index;

use std.stack;

int main() {
    Stack<int> s = [1, 2];
    int total = 0;
    for x in s {
        total += x;
    }
    return total;
}
