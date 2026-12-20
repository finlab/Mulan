unit cursor_value_move;

use cstd.stdio;
use std.cursors;

nocopy struct Owned {
    int value;
    Owned() { value = 0; }
    Owned(int x) { value = x; }
}

int main() {
    int i = 0;
    Cursor<Owned> cursor = Cursor<Owned>(lambda [ref i] () => {
        if i >= 2 { return None; }
        i += 1;
        return Some(Owned(i * 3));
    });
    int total = 0;
    for move item in cursor {
        total += item.value;
    }
    if total != 9 { return 1; }

    int j = 0;
    Cursor<Owned> second = Cursor<Owned>(lambda [ref j] () => {
        if j >= 2 { return None; }
        j += 1;
        return Some(Owned(j * 4));
    });
    Owned[] items = second.to_array();
    if items.length() != 2 or items[0].value != 4 or items[1].value != 8 {
        return 2;
    }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"cursor value move ok"); }
    return 0;
}
