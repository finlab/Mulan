unit para_for_parallel;

use cstd.stdio;

shared class Counter {
private:
    int n;
public:
    Counter(int x) { n = x; }
    void add(int x) { lock { n += x; } }
    int get() const { lock { return n; } }
}

struct Sq {
    int v;
}

int main() {
    int base = 10;
    Counter c = new Counter(0);
    int[4] a = [1, 2, 3, 4];
    para for x in a {
        c.add(x + base);
    }
    if c.get() != 50 { return 1; }

    para for i, x in a {
        c.add(i as int);
    }
    if c.get() != 56 { return 2; }

    para for x in 0..4 {
        c.add(x);
    }
    if c.get() != 62 { return 3; }

    int[] d = [1, 2, 3];
    para for x in d {
        c.add(x);
    }
    if c.get() != 68 { return 4; }

    Sq[2] sq = [Sq(1), Sq(2)];
    para for x in sq {
        if x.v > 0 { c.add(1); }
    }
    if c.get() != 70 { return 5; }

    int[] empty = [];
    para for x in empty {
        c.add(1);
    }
    if c.get() != 70 { return 6; }

    bool caught = false;
    try {
        para for x in a {
            if x == 2 { throw InvalidOperationException(); }
        }
    } catch (Exception e) {
        caught = true;
    }
    if not caught { return 7; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"para for parallel ok"); }
    return 0;
}
