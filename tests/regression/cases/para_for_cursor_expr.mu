unit para_for_cursor_expr;

use cstd.stdio;

struct Counter {
    int i;
    Option<int> next() {
        if i >= 4 { return None; }
        i = i + 1;
        return Some(i * 10);
    }
}

struct Source {
    byte _;
    Counter iterator() {
        Counter c = { 0 };
        return c;
    }
}

class Item {
public:
    int v;
    Item(int x) { v = x; }
}

int main() {
    Source s = {};
    int[] values = para for x in s { x + 1 };
    if values.length() != 4 or values[0] != 11 or values[1] != 21 or values[2] != 31 or
        values[3] != 41 {
        return 1;
    }

    Counter empty = { 10 };
    int[] none = para for x in empty { x };
    if none.length() != 0 { return 2; }

    Counter c = { 0 };
    Item[] items = para for x in c { new Item(x * 2) };
    if items.length() != 4 or items[0].v != 20 or items[3].v != 80 { return 3; }

    bool caught = false;
    Counter c2 = { 0 };
    try {
        int[] bad = para for x in c2 {
            if x == 20 { throw InvalidOperationException(); }
            x
        };
        if bad.length() != 0 { return 4; }
    } catch (Exception e) {
        caught = true;
    }
    if not caught { return 5; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"para for cursor expr ok"); }
    return 0;
}
