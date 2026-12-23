unit deque_first_nocopy;

use std.deque;

nocopy struct O {
    int v;
    O(int x) { v = x; }
    O(move O other) { v = other.v; other.v = -1; }
    ~O() {}
    void operator=(move O other) { v = other.v; other.v = -1; }
}

int main() {
    Deque<O> d = new Deque<O>();
    d.push_back(O(1));
    Option<O> first = d.first();
    return 0;
}
