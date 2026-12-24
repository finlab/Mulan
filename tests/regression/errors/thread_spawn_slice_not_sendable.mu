unit thread_spawn_slice_not_sendable;
use std.thread;
int main() {
    int[] a = [1, 2, 3];
    JoinHandle<int> handle = spawn(lambda [a] () => a[0]);
    if handle.join().is_err() { return 1; }
    return 0;
}
