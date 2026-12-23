unit queue_peek_nocopy;

use std.queue;

nocopy struct O {
    int v;
    O(int x) { v = x; }
    O(move O other) { v = other.v; other.v = -1; }
    ~O() {}
    void operator=(move O other) { v = other.v; other.v = -1; }
}

int main() {
    Queue<O> q = new Queue<O>();
    q.push(O(1));
    Option<O> front = q.peek();
    return 0;
}
