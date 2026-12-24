// vector_guard_acquire_fail — a conflicting protocol guard acquisition throws from the
// guard call before the binding/loop begins; no release runs for the unacquired guard and
// the existing cursor/borrow remains usable.
unit vector_guard_acquire_fail;

use cstd.stdio;
use std.vector;

int main() {
    Vector<int> v = [1, 2, 3];
    int caught = 0;
    {
        VectorItemsMutCursor<int> m = v.items_mut();
        try {
            for const ref x in v { caught += 100; }
        } catch (BorrowConflictException e) { caught += 1; }
        try {
            const ref int r = v[0];
            caught += 1000;
        } catch (BorrowConflictException e) { caught += 2; }
        if not m.next() { return 7; }
        m.current() = 9;
    }
    int after = 0;
    try { v.push_back(4); } catch (BorrowConflictException e) { after = 1; }
    // SAFETY: probe driver prints through C stdio.
    unsafe {
        printf(c"caught=%d after=%d v0=%d len=%ld\n", caught, after, v[0], v.length());
        if caught != 3 or after != 0 or v[0] != 9 or v.length() != 4 {
            return 1;
        }
    }
    return 0;
}
