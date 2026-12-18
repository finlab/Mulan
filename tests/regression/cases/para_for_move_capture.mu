unit para_for_move_capture;

use cstd.stdio;
use std.mem;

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
        // SAFETY: test driver owns the counter.
        unsafe { moves += 1; }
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
            // SAFETY: test driver owns the counter.
            unsafe { frees += 1; }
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
        if frees != 3 { printf(c"expr frees %d\n", frees); return 2; }

        {
            Res[2] a = [Res(4), Res(5)];
            para for move x in a {
                if x.p[0] < 4 { puts(c"bad stmt element"); }
            }
        }
        if frees != 5 { printf(c"stmt frees %d\n", frees); return 3; }
        puts(c"para for move capture ok");
    }
    return 0;
}
