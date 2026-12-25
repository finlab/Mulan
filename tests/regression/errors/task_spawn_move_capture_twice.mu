unit task_spawn_move_capture_twice;

use std.fiber;

nocopy struct Res {
    int* p;
    Res() { p = null; }
    Res(int v) { p = null; }
    Res(move Res o) { p = o.p; o.p = null; }
    void operator=(move Res o) { p = o.p; o.p = null; }
    ~Res() { }
}

// S16.1.R06.4: a move-only capture transfers ownership once; a second spawn cannot
// capture the moved-from local.
int main() {
    Res r = Res(1);
    FiberGroup group = new FiberGroup();
    group.spawn(lambda [r] () => { int x = 1; });
    group.spawn(lambda [r] () => { int x = 2; });
    return 0;
}
