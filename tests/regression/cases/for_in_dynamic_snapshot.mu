// for_in_dynamic_snapshot — a value for-in over T[] keeps the sequence view fixed at loop
// entry, so rebinding the source variable mid-loop does not change what is iterated.
unit for_in_dynamic_snapshot;

use cstd.stdio;

int main() {
    // SAFETY: test driver.
    unsafe {
        int[] a = new int[3];
        a[0] = 1;
        a[1] = 2;
        a[2] = 3;
        int sum = 0;
        int iterations = 0;
        for x in a {
            iterations += 1;
            a = new int[1];
            sum += x;
        }
        printf(c"iter=%d sum=%d len=%ld\n", iterations, sum, a.length());
    }
    return 0;
}
