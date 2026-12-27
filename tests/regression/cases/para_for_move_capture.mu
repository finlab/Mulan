unit para_for_move_capture;

use cstd.stdio;
use std.mem;
use std.atomic;

// S16.1.R06.4 / S16.2.R02.3: a `para for` element binding can transfer a move-only
// element into each task environment.

unsafe int frees;
unsafe int moves;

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
        // SAFETY: test driver owns the counter; tasks run on different carriers.
        unsafe { atomic_fetch_add(&moves, 1, MemoryOrder.Relaxed); }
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
            // SAFETY: test driver owns the counter; destructors run on parallel carriers.
            unsafe { atomic_fetch_add(&frees, 1, MemoryOrder.Relaxed); }
        }
    }
}

int main() {
    // SAFETY: test driver owns counters and buffers.
    unsafe {
        {
            Res[3] a = [Res(1), Res(2), Res(3)];
            int[] r = para for move x in a { x.p[0] * 10 };
            if r[0] != 10 or r[1] != 20 or r[2] != 30 {
                puts(c"bad expr result");
                return 1;
            }
        }
        int freed = 0;
        // SAFETY: read of the test counter through its atomic API.
        unsafe { freed = atomic_load(&frees, MemoryOrder.Acquire); }
        if freed != 3 { printf(c"expr frees %d\n", freed); return 2; }

        {
            Res[2] a = [Res(4), Res(5)];
            para for move x in a {
                if x.p[0] < 4 { puts(c"bad stmt element"); }
            }
        }
        // SAFETY: read of the test counter through its atomic API.
        unsafe { freed = atomic_load(&frees, MemoryOrder.Acquire); }
        if freed != 5 { printf(c"stmt frees %d\n", freed); return 3; }
        puts(c"para for move capture ok");
    }
    return 0;
}
