// for_in_cursor_protocol — implementing IRefCursor / IConstRefCursor is the guarded-cursor
// contract: borrowed for-in over named cursors, cursor temporaries and generic constrained
// cursors is safe without `unsafe`. Struct cursors without a protocol still need unsafe.
unit for_in_cursor_protocol;

use cstd.stdio;
use std.vector;
use std.cursors;

struct RefCursorInt : IRefCursor<int> {
    int[3] data;
    int index;

    bool next() {
        if index >= 3 { return false; }
        index += 1;
        return true;
    }

    ref int current() { return data[index - 1]; }
}

int bump_generic<T>(ref T cursor) where T: IRefCursor<int> {
    int total = 0;
    for ref x in cursor {
        x += 1;
        total += x;
    }
    return total;
}

int main() {
    Vector<int> v = [1, 2, 3];
    int read_total = 0;
    {
        VectorItemsCursor<int> it = v.items();
        for const ref x in it {
            read_total += x;
        }
    }
    int write_total = 0;
    {
        VectorItemsMutCursor<int> mut = v.items_mut();
        for ref x in mut {
            x += 10;
            write_total += x;
        }
    }
    // A generic constrained cursor is also safe without unsafe.
    RefCursorInt local = {};
    local.data[0] = 4;
    local.data[1] = 5;
    local.data[2] = 6;
    int generic_total = bump_generic(local);
    // SAFETY: probe driver prints through C stdio.
    unsafe {
        printf(c"read=%d write=%d v0=%d generic=%d d0=%d\n", read_total, write_total,
               v[0], generic_total, local.data[0]);
        if read_total != 6 or write_total != 36 or v[0] != 11 {
            return 1;
        }
        if generic_total != 18 or local.data[0] != 5 {
            return 2;
        }
    }
    return 0;
}
