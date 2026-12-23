unit queue_for_in_no_index;

use std.queue;

int main() {
    Queue<int> q = [1, 2];
    int total = 0;
    for x in q {
        total += x;
    }
    return total;
}
