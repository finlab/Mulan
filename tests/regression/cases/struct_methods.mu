unit struct_methods;

use cstd.stdio;

struct Counter {
    int v;

    void inc() { v += 1; }
    void add(int x) { v += x; }
    int get() { return v; }
    int twice() { return get() * 2; }
    int pick(int x) { return x + v; }
}

struct Box { Counter c; }

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Counter c = {0};
        c.inc();
        c.add(3);
        if c.get() != 4 { puts(c"get failed"); return 1; }
        if c.twice() != 8 { puts(c"implicit call failed"); return 2; }
        if c.pick(1) != 5 { puts(c"pick failed"); return 3; }

        Counter[2] arr = [];
        arr[1].add(7);
        if arr[1].get() != 7 { puts(c"array receiver failed"); return 4; }

        Box b = {};
        b.c.add(9);
        if b.c.get() != 9 { puts(c"field receiver failed"); return 5; }

        puts(c"struct methods ok");
    }
    return 0;
}
