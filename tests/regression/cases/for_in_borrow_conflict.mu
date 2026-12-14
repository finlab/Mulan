// for_in_borrow_conflict — rebinding a borrowed T[] handle (directly or through an alias)
// raises BorrowConflictError; writing element values through `for ref` stays legal.
unit for_in_borrow_conflict;

use cstd.stdio;

int main() {
    // SAFETY: test driver.
    unsafe {
        int[] a = new int[3];
        a[0] = 1;
        a[1] = 2;
        a[2] = 3;
        int caught = 0;
        try {
            for ref x in a { a = new int[6]; }
        } catch (BorrowConflictError e) {
            caught = 1;
        }
        int[] b = a;
        int alias = 0;
        try {
            for ref x in a { b = new int[1]; }
        } catch (BorrowConflictError e) {
            alias = 1;
        }
        int sum = 0;
        for ref x in a {
            x = x + 1;
            sum += x;
        }
        printf(c"caught=%d alias=%d sum=%d len=%ld\n", caught, alias, sum, a.length());
    }
    return 0;
}
