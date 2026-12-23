unit queue_clone_nocopy;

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
    Queue<O> copy = q.clone();
    return copy.length() as int;
}
