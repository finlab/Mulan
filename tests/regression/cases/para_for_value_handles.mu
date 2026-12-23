// para_for_value_handles — `para for` value results with class handles retain/release
// each result slot exactly once across the task boundary.
unit para_for_value_handles;

use cstd.stdio;

class Item {
public:
    int v;
    Item(int x) { v = x; }
}

int main() {
    int[3] a = [1, 2, 3];
    int total = 0;
    for round in 0..20 {
        Item[] items = para for x in a { new Item(x) };
        if items.length() != 3 { return 1; }
        for i in 0..items.length() {
            total += items[i].v;
        }
    }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { printf(c"total=%d\n", total); }
    return 0;
}
