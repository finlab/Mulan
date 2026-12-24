unit para_for_expr;

use cstd.stdio;

struct Vec {
    int[] d;
    isize length() const { return d.length(); }
    int operator[](isize i) const { return d[i]; }
}

shared class Counter {
private:
    int n;
public:
    Counter(int x) { n = x; }
    void add(int x) { lock { n += x; } }
    int get() const { lock { return n; } }
}

class Item {
public:
    int v;
    Item(int x) { v = x; }
}

int main() {
    int[3] a = [1, 2, 3];
    int[] b = para for x in a {
        int t = x * 2;
        t
    };
    if b.length() != 3 or b[0] != 2 or b[1] != 4 or b[2] != 6 { return 1; }

    int[] d = [4, 5, 6];
    int[] e = para for x in d { x + 1 };
    if e.length() != 3 or e[0] != 5 or e[1] != 6 or e[2] != 7 { return 2; }

    Vec v = { [2, 3, 4] };
    int[] f = para for x in v { x * 10 };
    if f.length() != 3 or f[0] != 20 or f[1] != 30 or f[2] != 40 { return 3; }

    int[] g = para for x in 0..6 step 2 { x };
    if g.length() != 3 or g[0] != 0 or g[1] != 2 or g[2] != 4 { return 4; }

    int[] h = para for x in 3..=1 step -1 { x * 2 };
    if h.length() != 3 or h[0] != 6 or h[1] != 4 or h[2] != 2 { return 5; }

    int[6] s = [0, 1, 2, 3, 4, 5];
    int[] stride = para for x in s step 2 { x * 10 };
    if stride.length() != 3 or stride[0] != 0 or stride[1] != 20 or stride[2] != 40 {
        return 6;
    }

    int[2] a2 = [7, 9];
    int[] indexed = para for idx, x in a2 { x + idx as int };
    if indexed.length() != 2 or indexed[0] != 7 or indexed[1] != 10 { return 7; }

    int[] z = para for x in 0..0 { x };
    int[] empty_src = [];
    int[] z2 = para for x in empty_src { x };
    if z.length() != 0 or z2.length() != 0 { return 8; }

    Item[] items = para for x in a { new Item(x + 10) };
    if items.length() != 3 or items[0].v != 11 or items[2].v != 13 { return 9; }

    Counter c = new Counter(0);
    para for x in a {
        c.add(x);
    }
    int[] merged = para for x in a {
        c.add(1);
        x
    };
    if merged.length() != 3 or c.get() != 9 { return 10; }

    bool caught = false;
    try {
        int[] bad = para for x in a {
            if x == 2 { throw InvalidOperationException(); }
            x
        };
        if bad.length() != 0 { return 11; }
    } catch (Exception ex) {
        caught = true;
    }
    if not caught { return 12; }

    para for x in a { x * 2 };

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"para for expr ok"); }
    return 0;
}
