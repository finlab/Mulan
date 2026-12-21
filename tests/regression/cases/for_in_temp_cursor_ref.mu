unit for_in_temp_cursor_ref;

use cstd.stdio;
use std.vector;

// A cursor temporary is a hidden local whose lifetime covers the loop, so `for const ref` /
// `for ref` can iterate `v.items()` / `v.items_mut()` without a named cursor binding.
int main() {
    Vector<int> v = [1, 2, 3];
    int total = 0;
    int guarded = 0;
    // SAFETY: std.vector item cursors carry a borrow guard for the loop; only elements are written.
    unsafe {
        for const ref x in v.items() {
            total += x;
            try {
                v.push_back(9);
            } catch (BorrowConflictError e) {
                guarded += 1;
            }
        }
        for ref x in v.items_mut() {
            x += 10;
        }
    }
    int threw = 0;
    try {
        v.push_back(4);
    } catch (BorrowConflictError e) {
        threw = 1;
    }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        printf(c"total=%d guarded=%d v0=%d v2=%d threw=%d len=%zd\n", total, guarded,
               v[0], v[2], threw, v.length());
        if guarded != 3 {
            return 1;
        }
        if v[0] != 11 or v[2] != 13 {
            return 2;
        }
        if threw != 0 {
            return 3;
        }
        if v.length() != 4 {
            return 4;
        }
    }
    return 0;
}
