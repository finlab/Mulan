unit variant_move_payload_hook;

use cstd.stdio;
use std.mem;

unsafe int live;

nocopy struct M {
    public int v;
    M(int x) {
        v = x;
        // SAFETY: single-threaded test counter.
        unsafe { live += 1; }
    }
    M(move M o) {
        v = o.v;
        o.v = -1;
        // SAFETY: single-threaded test counter.
        unsafe { live += 1; }
    }
    void operator=(move M o) { v = o.v; o.v = -1; }
    ~M() {
        // SAFETY: single-threaded test counter.
        unsafe { live -= 1; }
    }
}

int main() {
    // SAFETY: the single-threaded test driver owns its counter and raw slot.
    unsafe {
        {
            M* slot = alloc_object_array<M>(1);
            M* keep = slot;
            {
                M seed = M(7);
                construct_at<M>(slot, move seed);
            }
            Option<M> option = Some(move slot[0]);
            destroy_at<M>(keep);
            free_object_array<M>(keep, 1);
            if live != 1 { return 1; }
            if (move option).unwrap().v != 7 { return 2; }
        }
        if live != 0 { return 3; }
        puts(c"variant move payload hook ok");
    }
    return 0;
}
