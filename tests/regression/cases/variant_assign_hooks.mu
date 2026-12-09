unit variant_assign_hooks;

use cstd.stdio;

unsafe int assigns;
unsafe int move_assigns;
unsafe int copies;
unsafe int moves;
unsafe int drops;

struct Res {
    int v;
    Res() { v = 0; }
    Res(int x) { v = x; }
    Res(const ref Res o) {
        v = o.v;
        // SAFETY: the test driver owns the counters.
        unsafe { copies += 1; }
    }
    Res(move Res o) {
        v = o.v;
        o.v = -1;
        // SAFETY: the test driver owns the counters.
        unsafe { moves += 1; }
    }
    void operator=(const ref Res o) {
        v = o.v;
        // SAFETY: the test driver owns the counters.
        unsafe { assigns += 1; }
    }
    void operator=(move Res o) {
        v = o.v;
        o.v = -1;
        // SAFETY: the test driver owns the counters.
        unsafe { move_assigns += 1; }
    }
    ~Res() {
        // SAFETY: the test driver owns the counters.
        unsafe { drops += 1; }
    }
}

variant Slot { Full Res; Empty; }

int value_of(Slot s) {
    if s is Full(r) { return r.v; }
    return -1;
}

int main() {
    // SAFETY: the test driver owns the counters and reads its own values.
    unsafe {
        Slot a = Full(Res(5));
        Slot b = Full(Res(1));
        int before = assigns;
        b = a;
        if assigns != before + 1 { puts(c"same tag assign"); return 1; }
        if value_of(b) != 5 { puts(c"same tag value"); return 2; }
        if value_of(a) != 5 { puts(c"same tag source"); return 3; }

        Slot c = Full(Res(9));
        before = move_assigns;
        c = move a;
        if move_assigns != before + 1 { puts(c"same tag move assign"); return 4; }
        if value_of(c) != 5 { puts(c"same tag move value"); return 5; }

        int drops_before = drops;
        b = Empty();
        if drops != drops_before + 1 { puts(c"different tag release"); return 6; }
        if value_of(b) != -1 { puts(c"different tag value"); return 7; }

        before = copies;
        Slot d = c;
        if copies != before + 1 { puts(c"copy construct"); return 8; }
        b = d;
        if value_of(b) != 5 { puts(c"empty to full value"); return 9; }

        puts(c"variant assign hooks ok");
    }
    return 0;
}
