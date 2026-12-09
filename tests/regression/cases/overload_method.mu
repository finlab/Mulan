unit overload_method;

use cstd.stdio;

// Instance, static, and unqualified-this calls resolve member overloads by argument type
// and value category (S06.3.R01).

struct Box {
    int v;
    Box(int x) { v = x; }
    Box(const ref Box o) { v = o.v; }
    void operator=(const ref Box o) { v = o.v; }
    Box(move Box o) { v = o.v; o.v = -1; }
    void operator=(move Box o) { v = o.v; o.v = -1; }
    ~Box() { }

    int put(const ref Box o) { v = o.v + 10; return 1; }
    int put(move Box o) { v = o.v + 20; o.v = -1; return 2; }

    static int make(int x) { return x + 100; }
    static int make(Box b) { return b.v + 200; }

    int via_this(const ref Box o) { return put(o); }
    int via_this(move Box o) { return put(move o); }
}

int main() {
    Box a = Box(1);
    Box b = Box(2);
    int x = b.put(a);
    int y = b.put(move a);
    Box c = Box(3);
    int z = Box.make(4);
    int w = Box.make(c);
    Box d = Box(5);
    Box e = Box(6);
    int t = e.via_this(d);
    int u = e.via_this(move d);
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { printf(c"%d %d %d %d %d %d\n", x, y, z, w, t, u); }
    return 0;
}
