unit stack_clone_nocopy;

use std.stack;

nocopy struct O {
    int v;
    O(int x) { v = x; }
    O(move O other) { v = other.v; other.v = -1; }
    ~O() {}
    void operator=(move O other) { v = other.v; other.v = -1; }
}

int main() {
    Stack<O> s = new Stack<O>();
    s.push(O(1));
    Stack<O> copy = s.clone();
    return copy.length() as int;
}
