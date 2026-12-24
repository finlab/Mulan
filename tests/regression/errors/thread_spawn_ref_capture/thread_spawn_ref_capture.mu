unit thread_spawn_ref_capture;
use std.thread;
int main() {
    int x = 0;
    JoinHandle<int> handle = spawn(lambda [ref x] () => { x += 1; return 0; });
    return 0;
}
