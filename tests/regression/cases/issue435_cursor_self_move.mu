unit issue435_cursor_self_move;

use cstd.stdio;
use std.vector;

int main() {
    Vector<int> v = [1, 2, 3];
    {
        VectorItemsCursor<int> it = v.items();
        it = move it;
        bool read_threw = false;
        try {
            v.push_back(9);
        } catch (BorrowConflictException e) {
            read_threw = true;
        }
        if not read_threw { return 1; }
    }
    {
        VectorItemsMutCursor<int> m = v.items_mut();
        m = move m;
        bool mut_threw = false;
        try {
            v.push_back(8);
        } catch (BorrowConflictException e) {
            mut_threw = true;
        }
        if not mut_threw { return 2; }
    }
    v.push_back(4);
    if v.length() != 4 { return 3; }
    // SAFETY: the test prints through C stdio.
    unsafe { puts(c"cursor self move ok"); }
    return 0;
}
