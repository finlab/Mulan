unit op_result_owned;

use cstd.stdio;
use std.mem;

// A member operator and a user operator[] return an owned value: initializing a local from
// it transfers the value instead of copying and leaking the temporary.
unsafe int allocs;
unsafe int frees;

struct Buf {
    int* p;

    Buf(int n) {
        // SAFETY: the test owns this buffer.
        unsafe {
            p = mu_alloc(8 as usize) as int*;
            allocs += 1;
            p[0] = n;
        }
    }

    Buf(const ref Buf o) {
        // SAFETY: the test owns this buffer.
        unsafe {
            p = mu_alloc(8 as usize) as int*;
            allocs += 1;
            p[0] = o.p[0];
        }
    }

    Buf(move Buf o) { p = o.p; o.p = null; }

    void operator=(const ref Buf o) {
        // SAFETY: release the old block, then copy the source.
        unsafe {
            if p != null { mu_free(p as void*); frees += 1; }
            p = mu_alloc(8 as usize) as int*;
            allocs += 1;
            p[0] = o.p[0];
        }
    }

    void operator=(move Buf o) {
        // SAFETY: release the old block, then take the source.
        unsafe {
            if p != null { mu_free(p as void*); frees += 1; }
        }
        p = o.p;
        o.p = null;
    }

    ~Buf() {
        // SAFETY: the pointer is null or was allocated by mu_alloc.
        unsafe {
            if p != null { frees += 1; mu_free(p as void*); p = null; }
        }
    }

    Buf operator-() const {
        // SAFETY: the buffer is owned by this value.
        unsafe {
            Buf r = Buf(0 - p[0]);
            return move r;
        }
    }

    Buf operator[](isize i) const {
        // SAFETY: the buffer is owned by this value.
        unsafe {
            Buf r = Buf(p[0] + i as int);
            return move r;
        }
    }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        {
            Buf a = Buf(1);
            Buf neg = -a;
            Buf sub = a[3];
            printf(c"values %d %d\n", neg.p[0], sub.p[0]);
        }
        printf(c"allocs %d frees %d\n", allocs, frees);
    }
    return 0;
}


