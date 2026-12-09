unit move_managed_arg;

use cstd.stdio;

// A by-value parameter of a managed struct (no destructor in its tree) is borrowed by
// the callee, so a moved argument is materialized into an owned temporary: the transfer
// must release exactly once and the source must not be freed twice.

unsafe int live;

class P {
    P() {
        // SAFETY: the test driver owns this counter.
        unsafe { live += 1; }
    }
    ~P() {
        // SAFETY: the test driver owns this counter.
        unsafe { live -= 1; }
    }
}

struct M {
    P p;
}

void sink(M m) {
    // SAFETY: the test driver only reads its own copy.
    unsafe {
        if m.p == null { }
    }
}

int main() {
    {
        M m = {};
        m.p = new P();
        sink(move m);
    }
    // SAFETY: reading the test-driver counter.
    unsafe {
        printf(c"live %d\n", live);
        if live != 0 { return 1; }
        puts(c"move managed arg ok");
    }
    return 0;
}
