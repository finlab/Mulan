unit fiber_spawn_capture_array;

use std.fiber;

// A non-sendable `int[]` handle must not enter a fiber task through spawn's closure.
int main() {
    int[] data = new int[4];
    Fiber<int> f = spawn<int>(lambda [data] () => data.length() as int);
    return 0;
}
