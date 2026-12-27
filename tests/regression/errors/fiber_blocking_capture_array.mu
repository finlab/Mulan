unit fiber_blocking_capture_array;

use std.fiber;

// A non-sendable `int[]` handle must not enter a blocking job through its closure.
int main() {
    int[] data = new int[4];
    Fiber<int> f = blocking<int>(lambda [data] () => data.length() as int);
    return 0;
}
