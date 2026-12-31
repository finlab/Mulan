unit stack_overflow_catch_cleanup;

use cstd.stdio;
use std.fiber;

unsafe int live = 0;
unsafe int dtors = 0;
unsafe int catches = 0;

class R {
    public int id;
    R(int x) { id = x; // SAFETY: counter.
        unsafe { live += 1; } }
    ~R() { // SAFETY: counter.
        unsafe { live -= 1; dtors += 1; } }
}

int rec(int n) {
    R r = new R(n);
    try {
        return rec(n + 1) + 0;
    } catch (StackOverflowException e) {
        // SAFETY: counter.
        unsafe { catches += 1; }
        return n;
    }
}

int main() {
    Fiber<int> f = spawn<int>(lambda () => rec(0), 131072);
    Result<int, JoinError> r = f.join();
    int v = -1;
    match r { Ok(x): { v = x; } Err(_): { v = -1; } }
    if v < 0 { return 1; }
    // SAFETY: counter reads.
    unsafe {
        if catches != 1 { return 2; }
        if live != 0 { return 3; }
        if dtors != v + 1 { return 4; }
        printf(c"ok catches=1 live=0\n");
        fflush(null);
    }
    return 0;
}
