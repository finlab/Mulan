unit para_move_capture;

use cstd.stdio;
use std.mem;

// S16.1.R06.4: move-only captures transfer ownership into the task environment;
// copyable captures keep the source intact and use the copy hook when declared.

unsafe int res_frees;
unsafe int buf_frees;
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
            unsafe { res_frees += 1; }
        }
    }
}

nocopy struct Wrap {
    Res r;
}

nocopy struct Pod {
    int x;
}

nomove struct Buf {
    int* p;
    Buf(int n) {
        p = mu_alloc(8) as int*;
        // SAFETY: storage allocated above.
        unsafe { p[0] = n; }
    }
    Buf(const ref Buf o) {
        p = mu_alloc(8) as int*;
        // SAFETY: storage allocated above.
        unsafe { p[0] = o.p[0]; }
    }
    void operator=(const ref Buf o) {
        if &o == this { return; }
        if p != null {
            // SAFETY: this value owns the buffer.
            unsafe { mu_free(p as void*); }
        }
        p = mu_alloc(8) as int*;
        // SAFETY: storage allocated above.
        unsafe { p[0] = o.p[0]; }
    }
    ~Buf() {
        if p != null {
            // SAFETY: this value owns the buffer.
            unsafe { mu_free(p as void*); }
            p = null;
            // SAFETY: test driver owns the counter.
            unsafe { buf_frees += 1; }
        }
    }
}

int main() {
    // SAFETY: test driver owns counters and buffers.
    unsafe {
        {
            Res s = Res(41);
            int r = para { { s.p[0] + 1 } }[0];
            if r != 42 { puts(c"bad expression result"); return 1; }
        }
        if res_frees != 1 { printf(c"expr frees %d\n", res_frees); return 2; }

        {
            Res a = Res(1);
            Res b = Res(2);
            para {
                { if a.p[0] != 1 { puts(c"bad a"); } }
                { if b.p[0] != 2 { puts(c"bad b"); } }
            }
        }
        if res_frees != 3 { printf(c"stmt frees %d\n", res_frees); return 3; }

        {
            Wrap w = {};
            w.r = Res(7);
            int v = para { { w.r.p[0] + 1 } }[0];
            if v != 8 { puts(c"bad derived result"); return 4; }
        }
        if res_frees != 4 { printf(c"derived frees %d\n", res_frees); return 5; }

        {
            Pod p = {};
            p.x = 9;
            int v = para { { p.x + 1 } }[0];
            if v != 10 { puts(c"bad pod result"); return 6; }
        }

        {
            Buf b = Buf(5);
            int v = para { { b.p[0] + 2 } }[0];
            if v != 7 { puts(c"bad copy result"); return 7; }
            if b.p[0] != 5 { puts(c"source changed"); return 8; }
        }
        if buf_frees != 3 { printf(c"copy frees %d\n", buf_frees); return 9; }
        if moves != 8 { printf(c"moves %d\n", moves); return 10; }
        puts(c"para move capture ok");
    }
    return 0;
}
