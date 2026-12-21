unit variant_ghost_destructor;

use cstd.stdio;
use std.string;

unsafe int[4] slots = [10, 11, 12, 13];

struct Reg {
    int slot;
    Reg() { slot = 0; }
    Reg(int s) { slot = s; }
    Reg(const ref Reg o) { slot = o.slot; }
    Reg(move Reg o) { slot = o.slot; }
    void operator=(const ref Reg o) { slot = o.slot; }
    void operator=(move Reg o) { slot = o.slot; }
    ~Reg() {
        // SAFETY: probe-owned registry; slot is clamped to the table range.
        unsafe {
            int s = slot;
            if s < 0 or s > 3 { s = 3; }
            slots[s] = 99;
        }
    }
}

variant V {
    A Reg;
    B int;
}

unsafe int live_ns = 0;

nocopy struct NS {
    String s;
    NS(String v) : s(v) {}
    NS(move NS o) : s(move o.s) {}
    void operator=(move NS o) { s = move o.s; }
    ~NS() {
        // SAFETY: probe-owned counter.
        unsafe {
            if s.length() > 0 { live_ns += 1; }
        }
    }
}

struct Holder {
    Result<NS, int> r;
    Holder(NS c) : r(Ok(move c)) { }
}

// Constructing a non-first alternative must not destroy the zeroed first payload; a
// moved variant stored into a field/local must not destroy its payload twice.
int main() {
    { V v = V.B(0); }
    // SAFETY: probe registry read.
    unsafe {
        if slots[0] != 10 or slots[1] != 11 or slots[2] != 12 { return 1; }
    }
    { V v = V.A(Reg(2)); }
    // SAFETY: probe registry read; only slot 2 was destroyed.
    unsafe {
        if slots[2] != 99 or slots[0] != 10 or slots[1] != 11 { return 2; }
    }
    { Holder h = Holder(NS("holder-payload-string-value")); }
    { Result<NS, int> r = Ok(NS("return-payload-string-value")); }
    // SAFETY: probe counter read.
    unsafe { printf(c"live=%d\n", live_ns); }
    return 0;
}
