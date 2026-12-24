// for_in_borrow_conflict — fixed-storage dynamic arrays use the loop-start snapshot:
// rebinding the source handle and writing elements through aliases are shallow aliases
// and do not raise BorrowConflictException.
unit for_in_borrow_conflict;

use cstd.stdio;

int main() {
    // SAFETY: test driver.
    unsafe {
        int[] a = [1, 2, 3];
        int[] b = a;
        int iterations = 0;
        int sum = 0;
        for ref x in a {
            iterations += 1;
            x += 10;
            sum += x;
            a = new int[5];
            b = new int[2];
        }
        int[] c = [1, 2, 3];
        int csum = 0;
        for ref x in c {
            x = x + 1;
            csum += x;
        }
        printf(c"iter=%d sum=%d csum=%d a_len=%ld b_len=%ld\n", iterations, sum,
               csum, a.length(), b.length());
    }
    return 0;
}
