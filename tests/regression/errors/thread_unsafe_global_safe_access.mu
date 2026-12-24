unit thread_unsafe_global_safe_access;
use std.thread;
unsafe int g;
int main() {
    JoinHandle<int> handle = spawn(lambda () => g);
    if handle.join().is_err() { return 1; }
    return 0;
}
