// construct_at_array_unwind — a throwing element constructor returns the array storage to
// the unconstructed state for flat and nested static arrays (S13.3.R04.4).
unit construct_at_array_unwind;

use cstd.stdio;
use std.mem;

unsafe int alive;

nocopy nomove struct S {
    int v;
    S() {
        // SAFETY: test counter.
        unsafe {
            if alive == 2 { throw InvalidOperationException(); }
            alive = alive + 1;
        }
    }
    ~S() {
        // SAFETY: test counter.
        unsafe { alive = alive - 1; }
    }
}

int main() {
    // SAFETY: test driver.
    unsafe {
        S[4]* flat = alloc_object<S[4]>();
        int flat_alive = -1;
        try {
            construct_at<S[4]>(flat);
        } catch (InvalidOperationException e) {
            flat_alive = alive;
        }
        free_object<S[4]>(flat);
        alive = 0;
        S[2][2]* nested = alloc_object<S[2][2]>();
        int nested_alive = -1;
        try {
            construct_at<S[2][2]>(nested);
        } catch (InvalidOperationException e) {
            nested_alive = alive;
        }
        free_object<S[2][2]>(nested);
        printf(c"flat=%d nested=%d\n", flat_alive, nested_alive);
    }
    return 0;
}
