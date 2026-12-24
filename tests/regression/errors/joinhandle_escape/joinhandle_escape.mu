unit joinhandle_escape;
use std.thread;
int main() {
    JoinHandle<int> handle = spawn(lambda () => 1);
    para { { bool done = handle.is_finished(); } }
    return 0;
}
