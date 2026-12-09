unit variant_copy_hooks;

use cstd.stdio;

unsafe int copies;
unsafe int drops;
unsafe int moves;

struct Res {
    int v;
    Res() { v = 0; }
    Res(int x) { v = x; }
    Res(const ref Res o) {
        v = o.v;
        // SAFETY: the counter is only touched from the single-threaded test driver.
        unsafe { copies += 1; }
    }
    Res(move Res o) {
        v = o.v;
        o.v = -1;
        // SAFETY: the counter is only touched from the single-threaded test driver.
        unsafe { moves += 1; }
    }
    void operator=(const ref Res o) { v = o.v; }
    void operator=(move Res o) { v = o.v; o.v = -1; }
    ~Res() {
        // SAFETY: the counter is only touched from the single-threaded test driver.
        unsafe { drops += 1; }
    }
}

variant Slot { Full Res; Empty; }

int read_slot(Slot s) {
    if s is Full(r) { return r.v; }
    return 0;
}

Slot make_slot(int x) {
    Slot local = Full(Res(x));
    return local;
}

int main() {
    // SAFETY: the test driver owns the counters and reads its own values.
    unsafe {
        Slot a = Full(Res(5));
        int before = copies;
        Slot b = a;
        if copies != before + 1 { printf(c"copy count %d\n", copies - before); return 1; }
        if read_slot(b) != 5 { puts(c"copy value"); return 2; }
        if read_slot(a) != 5 { puts(c"source value"); return 3; }
        int before_moves = moves;
        Slot d = move b;
        if moves != before_moves + 1 { puts(c"move count"); return 9; }
        if d is Full(r) {
            if r.v != 5 { puts(c"move value"); return 10; }
        } else {
            return 11;
        }
        Slot c = make_slot(7);
        if read_slot(c) != 7 { puts(c"return value"); return 4; }
        match a {
            Full(r): {
                if r.v != 5 { puts(c"match value"); return 5; }
            }
            Empty: { puts(c"match alt"); return 6; }
        }
        if a is Full(x) {
            if x.v != 5 { puts(c"is value"); return 7; }
        } else {
            return 8;
        }
        puts(c"variant copy hooks ok");
    }
    return 0;
}
