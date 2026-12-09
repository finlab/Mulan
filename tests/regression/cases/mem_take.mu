unit mem_take;

use cstd.stdio;
use std.mem;

unsafe int allocs;
unsafe int frees;

struct Buf {
    int* p;
    Buf() noexcept {
        p = null;
    }
    Buf(int n) {
        p = mu_alloc(8) as int*;
        // SAFETY: storage allocated above.
        unsafe { p[0] = n; }
        // SAFETY: test counter.
        unsafe { allocs += 1; }
    }
    ~Buf() {
        if p != null {
            // SAFETY: test counter.
            unsafe { frees += 1; }
            mu_free(p as void*);
            p = null;
        }
    }
    Buf(const ref Buf o) noexcept {
        p = null;
        if o.p != null {
            p = mu_alloc(8) as int*;
            // SAFETY: storage allocated above; source owns 8 bytes.
            unsafe { p[0] = o.p[0]; }
        }
    }
    Buf(move Buf o) noexcept {
        p = o.p;
        o.p = null;
    }
    void operator=(const ref Buf o) noexcept {
        if p != null { mu_free(p as void*); }
        p = null;
        if o.p != null {
            p = mu_alloc(8) as int*;
            // SAFETY: storage allocated above; source owns 8 bytes.
            unsafe { p[0] = o.p[0]; }
        }
    }
    void operator=(move Buf o) noexcept {
        if p != null { mu_free(p as void*); }
        p = o.p;
        o.p = null;
    }
}

int main() {
    // SAFETY: the test uses stdout and its own allocations.
    unsafe {
        {
            Buf a = Buf(1);
            Buf old = replace<Buf>(a, Buf(2));
            printf(c"%d %d\n", old.p[0], a.p[0]);

            Buf out = take<Buf>(move a);
            printf(c"%d\n", out.p[0]);
            a = Buf(3);
            printf(c"%d\n", a.p[0]);
        }
        printf(c"%d %d\n", allocs, frees);

        int slot = 5;
        int prev = replace<int>(slot, 9);
        printf(c"%d %d\n", prev, slot);

        int d = 7;
        int taken = take_or_default<int>(d);
        printf(c"%d %d\n", taken, d);
    }
    return 0;
}
