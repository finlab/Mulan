// alloc_aligned — object storage honours alignof(T) for over-aligned value types, and the
// aligned allocator family round-trips (S13.3.R02.2).
unit alloc_aligned;

use cstd.stdio;
use std.mem;

align(64) struct S {
    int v;
}

int main() {
    // SAFETY: test driver.
    unsafe {
        S* p = alloc_object<S>();
        S* q = alloc_object_array<S>(2);
        void* r = alloc_aligned(24, 64);
        int rejected = 0;
        try {
            free_aligned(alloc_aligned(8, 3));
        } catch (InvalidOperationException e) {
            rejected = 1;
        }
        printf(c"p=%llu q=%llu r=%llu rejected=%d\n", (p as ulong) % 64,
               (q as ulong) % 64, (r as ulong) % 64, rejected);
        construct_at<S>(p);
        destroy_at<S>(p);
        free_object<S>(p);
        free_object_array<S>(q, 2);
        free_aligned(r);
    }
    return 0;
}
