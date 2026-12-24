unit issue436_retain_guard;

use cstd.stdio;
use std.vector;

unsafe int live;

struct Res {
    int v;
    Res(int x) {
        v = x;
        // SAFETY: single-threaded test counter.
        unsafe { live += 1; }
    }
    Res(const ref Res o) {
        v = o.v;
        // SAFETY: single-threaded test counter.
        unsafe { live += 1; }
    }
    Res(move Res o) {
        v = o.v;
        o.v = -1;
        // SAFETY: single-threaded test counter.
        unsafe { live += 1; }
    }
    void operator=(const ref Res o) { v = o.v; }
    void operator=(move Res o) { v = o.v; o.v = -1; }
    ~Res() {
        // SAFETY: single-threaded test counter.
        unsafe { live -= 1; }
    }
}

int main() {
    // SAFETY: the test owns its counter and stdout.
    unsafe {
        {
            Vector<Res> v = Vector<Res>();
            v.push_back(Res(1));
            v.push_back(Res(2));
            v.push_back(Res(3));
            bool threw = false;
            try {
                v.retain(lambda [ref v] (const ref Res r) => {
                    v.push_back(Res(9));
                    return true;
                });
            } catch (BorrowConflictException e) {
                threw = true;
            }
            if not threw { return 1; }
            if v.length() != 3 { return 2; }
            if live != 3 { return 3; }
            // The guard must be released after the failure: normal edits still work.
            v.push_back(Res(4));
            if live != 4 { return 4; }
        }
        if live != 0 { return 5; }
        puts(c"retain guard ok");
    }
    return 0;
}
