unit spawn_move_capture;

use cstd.stdio;
use std.mem;
use std.fiber;
use std.thread;

// S16.1.R06.4: move-only captures transfer ownership into the spawned callable's
// environment for lambda, FiberGroup.spawn, and std.thread.spawn. The source is left
// moved-from and the captured value is released exactly once.
unsafe int frees;
unsafe int seen;

nocopy struct Res {
    int* p;
    Res() { p = null; }
    Res(int v) {
        p = mu_alloc(8) as int*;
        // SAFETY: storage allocated above.
        unsafe { p[0] = v; }
    }
    Res(move Res o) {
        p = o.p;
        o.p = null;
    }
    void operator=(move Res o) {
        if p != null {
            // SAFETY: this value owns the buffer.
            unsafe { mu_free(p as void*); }
        }
        p = o.p;
        o.p = null;
    }
    ~Res() {
        if p != null {
            // SAFETY: this value owns the buffer.
            unsafe { mu_free(p as void*); }
            p = null;
            // SAFETY: test-driver counter owned by this unit.
            unsafe { frees += 1; }
        }
    }
}

int main() {
    // SAFETY: test driver owns counters and buffers.
    unsafe {
        {
            Res r = Res(5);
            auto f = lambda [r] () => r.p[0] + 1;
            if f() != 6 { return 1; }
        }
        if frees != 1 { printf(c"lambda frees %d\n", frees); return 2; }

        {
            Res r = Res(41);
            FiberGroup group = new FiberGroup();
            group.spawn(lambda [r] () => {
                // SAFETY: test-driver counter owned by this unit.
                unsafe { seen = r.p[0] + 1; }
            });
            if group.join().is_err() { return 3; }
            if seen != 42 { return 4; }
        }
        if frees != 2 { printf(c"task frees %d\n", frees); return 5; }

        {
            Res r = Res(8);
            Thread<int> handle = std.thread.spawn(lambda [r] () => r.p[0] + 2);
            Result<int, JoinError> result = handle.join();
            if result.is_err() { return 6; }
            if (move result).unwrap() != 10 { return 7; }
        }
        if frees != 3 { printf(c"thread frees %d\n", frees); return 8; }

        {
            Res r = Res(3);
            delegate () => void body = lambda [r] () => {
                // SAFETY: test-driver counter owned by this unit.
                unsafe { seen = r.p[0] * 2; }
            };
            FiberGroup group = new FiberGroup();
            group.spawn(body);
            if group.join().is_err() { return 9; }
            if seen != 6 { return 10; }
        }
        if frees != 4 { printf(c"delegate frees %d\n", frees); return 11; }
        puts(c"spawn move capture ok");
    }
    return 0;
}
