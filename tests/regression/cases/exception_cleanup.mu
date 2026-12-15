unit exception_cleanup;

use cstd.stdio;

unsafe int live;

class Guard {
    int tag;
    Guard(int t) {
        tag = t;
        // SAFETY: the test driver owns this counter.
        unsafe { live += 1; }
    }
    ~Guard() {
        // SAFETY: the test driver owns this counter.
        unsafe { live -= 1; }
    }
}

const class Err : Exception {
    Err() { }
}

int boom() {
    Guard a = new Guard(1);
    Guard b = new Guard(2);
    // SAFETY: the test deliberately throws to exercise unwinding cleanup.
    unsafe { throw new Err(); }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        try {
            boom();
        } catch (Err e) {
            printf(c"%d\n", live);
        }
    }
    return 0;
}