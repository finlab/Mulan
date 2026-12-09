unit variant_payload_dtor;

use cstd.stdio;

// A variant destructor destroys only the active payload and calls its hooks (S07.4.R07.4);
// reassignment destroys the previous payload first.

unsafe int drops;

struct Guard {
    int v;

    Guard(int x) { v = x; }
    Guard(const ref Guard o) { v = o.v; }
    void operator=(const ref Guard o) { v = o.v; }
    Guard(move Guard o) { v = o.v; o.v = -1; }
    void operator=(move Guard o) { v = o.v; o.v = -1; }

    // SAFETY: the counter is only touched from the single-threaded test driver.
    ~Guard() { unsafe { drops += 1; } }
}

variant Slot {
    Full Guard;
    Empty;
}

int main() {
    Slot full = Full(Guard(7));
    if full is Full(g) {
        if g.v != 7 { return 1; }
    } else {
        return 2;
    }
    int before = 0;
    // SAFETY: the counter is only read from the single-threaded test driver.
    unsafe { before = drops; }
    // The active payload is destroyed exactly once by the reassignment.
    full = Empty();
    // SAFETY: the counter is only read from the single-threaded test driver.
    unsafe {
        if (drops != before + 1) { return 3; }
    }
    // SAFETY: the counter is only read from the single-threaded test driver.
    unsafe { before = drops; }
    {
        Slot scoped = Full(Guard(11));
        if scoped is Full(scoped_guard) {
            if scoped_guard.v != 11 { return 4; }
        } else {
            return 5;
        }
    }
    // SAFETY: the counter is only read from the single-threaded test driver.
    unsafe {
        // The block-scoped payload must have been destroyed (the temporary's own
        // destruction may also be elided, so only a lower bound is asserted).
        if (drops < before + 1) { return 6; }
        printf(c"variant payload dtor ok\n");
    }
    return 0;
}
