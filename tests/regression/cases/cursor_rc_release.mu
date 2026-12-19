unit cursor_rc_release;

use cstd.stdio;

unsafe int live;

class Item {
    int id;
    Item(int i) {
        id = i;
        // SAFETY: the test driver owns this counter.
        unsafe { live += 1; }
    }
    ~Item() {
        // SAFETY: the test driver owns this counter.
        unsafe { live -= 1; }
    }
}

struct Cursor {
    Item[] items;
    int i;
    Option<Item> next() {
        if i < items.length() as int {
            i += 1;
            return Some(items[i - 1]);
        }
        return None;
    }
}

class Src {
    Item[] items;
    Src() {
        items = new Item[3];
        for i in 0..3 { items[i] = new Item(i); }
    }
    Cursor iterator() {
        Cursor c = { items, 0 };
        return c;
    }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        {
            Src s = new Src();
            for it in s {
                if it.id < 0 { puts(c"never"); }
            }
        }
        if live != 0 { puts(c"cursor leak"); return 1; }
        puts(c"cursor rc release ok");
    }
    return 0;
}
