unit dynamic_array_no_guard;

use cstd.stdio;

// Fixed-storage T[] has no borrow guard: element writes through aliases are shallow,
// and rebinding the handle during iteration keeps iterating the loop-start snapshot.
int main() {
    // SAFETY: test driver.
    unsafe {
        int[] a = [1, 2, 3];
        int observed = 0;
        int snapshot = 0;
        for const ref x in a {
            a[0] = 50;
            if x == 50 { observed += 1; }
            snapshot += x;
            a = new int[2];
        }
        int[] b = [1, 2, 3];
        for const ref x in b {
            b[0] = 70;
            if x == 70 { observed += 1; }
            break;
        }
        printf(c"observed=%d snapshot=%d a_len=%ld b0=%d\n", observed, snapshot,
               a.length(), b[0]);
    }
    return 0;
}
