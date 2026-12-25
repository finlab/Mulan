unit stack_nocopy;

use std.stack;

nocopy struct M {
    public int v;
    M(int x) { v = x; }
    M(move M o) { v = o.v; o.v = -1; }
    void operator=(move M o) { v = o.v; o.v = -1; }
    ~M() { }
}

int main() {
    M[2] arr = [M(1), M(2)];
    Stack<M> s = arr;
    return s.length() as int - 2;
}
