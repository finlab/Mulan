unit move_by_value_hooks;

use cstd.stdio;

unsafe int live;

struct M {
    public int v;
    M(int x) {
        v = x;
        // SAFETY: single-threaded test counter.
        unsafe { live += 1; }
    }
    M(const ref M o) {
        v = o.v;
        // SAFETY: single-threaded test counter.
        unsafe { live += 1; }
    }
    M(move M o) {
        v = o.v;
        o.v = -1;
        // SAFETY: single-threaded test counter.
        unsafe { live += 1; }
    }
    void operator=(const ref M o) { v = o.v; }
    void operator=(move M o) { v = o.v; o.v = -1; }
    ~M() {
        // SAFETY: single-threaded test counter.
        unsafe { live -= 1; }
    }
}

void take(M value) {
}

void outer(M value) {
    take(move value);
}

int main() {
    // SAFETY: the single-threaded test driver owns its counter.
    unsafe {
        {
            M a = M(1);
            if live != 1 { return 1; }
            outer(move a);
            if live != 1 { return 2; }
        }
        if live != 0 { return 3; }
        puts(c"move by value hooks ok");
    }
    return 0;
}
