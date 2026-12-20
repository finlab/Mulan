unit deref_variant_copy;

use cstd.stdio;

unsafe int copies;

struct Res {
    int v;
    Res() { v = 0; }
    Res(int x) { v = x; }
    Res(const ref Res o) {
        v = o.v;
        // SAFETY: the counter is only touched from the single-threaded test driver.
        unsafe { copies += 1; }
    }
    Res(move Res o) { v = o.v; o.v = -1; }
    void operator=(const ref Res o) { v = o.v; }
    void operator=(move Res o) { v = o.v; o.v = -1; }
    ~Res() {}
}

variant Slot { Full Res; Empty; }

int read_slot(Slot s) {
    if s is Full(r) { return r.v; }
    return 0;
}

int main() {
    Slot a = Full(Res(5));
    // SAFETY: q points to a live variant local; the test checks dereferenced copies.
    unsafe {
        Slot* q = &a;
        int before = copies;
        Slot b = *q;
        if copies != before + 1 { return 1; }
        if read_slot(b) != 5 or read_slot(a) != 5 { return 2; }
        Slot d = Full(Res(7));
        d = *q;
        if read_slot(d) != 5 or read_slot(a) != 5 { return 3; }
        int seen = 0;
        match *q {
            Full(r): { seen = r.v; }
            Empty: { seen = -1; }
        }
        if seen != 5 { return 4; }
        if a is Full(inner) {
            if inner.v != 5 { return 5; }
        } else {
            return 6;
        }
    }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"deref variant copy ok"); }
    return 0;
}
