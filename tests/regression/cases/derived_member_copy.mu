unit derived_member_copy;

use cstd.stdio;

// A no-hook aggregate whose member declares lifecycle hooks copies/moves through a
// derived operation that calls the member's hook (07 S07.4.R07, decision A).

unsafe int copies;
unsafe int assigns;
unsafe int moves;
unsafe int move_assigns;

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
    void operator=(const ref Res o) {
        v = o.v;
        // SAFETY: the counter is only touched from the single-threaded test driver.
        unsafe { assigns += 1; }
    }
    void operator=(move Res o) {
        v = o.v;
        o.v = -1;
        // SAFETY: the counter is only touched from the single-threaded test driver.
        unsafe { move_assigns += 1; }
    }
    ~Res() {}
}

struct Holder {
    Res r;
    int tag;
}

struct Inner {
    Res r;
}

struct Outer {
    Inner i;
}

int main() {
    // SAFETY: the test driver owns the counters and reads its own values.
    unsafe {
        Holder a = {};
        a.r = Res(7);
        a.tag = 1;

        int before = copies;
        Holder b = a;
        if copies != before + 1 { puts(c"copy ctor count"); return 1; }
        if b.r.v != 7 or b.tag != 1 { puts(c"copy value"); return 2; }
        if a.r.v != 7 { puts(c"copy source"); return 3; }

        Holder c = {};
        c.r = Res(3);
        before = assigns;
        c = a;
        if assigns != before + 1 { puts(c"copy assign count"); return 4; }
        if c.r.v != 7 or c.tag != 1 { puts(c"assign value"); return 5; }

        before = moves;
        Holder d = move b;
        if moves != before + 1 { puts(c"move ctor count"); return 6; }
        if d.r.v != 7 { puts(c"move value"); return 7; }

        Holder e = {};
        e.r = Res(9);
        before = move_assigns;
        e = move c;
        if move_assigns != before + 1 { puts(c"move assign count"); return 8; }
        if e.r.v != 7 { puts(c"move assign value"); return 9; }

        // A literal field initialized from an lvalue is a copy, including nested members.
        Inner inner = { Res(4) };
        before = copies;
        Outer out = { inner };
        if copies != before + 1 { puts(c"literal copy count"); return 10; }
        if out.i.r.v != 4 { puts(c"literal value"); return 11; }
        before = copies;
        Outer copy = out;
        if copies != before + 1 { puts(c"nested copy count"); return 12; }

        puts(c"derived member copy ok");
    }
    return 0;
}
