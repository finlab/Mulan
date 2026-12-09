unit derived_array_member;

use cstd.stdio;

unsafe int copies;
unsafe int assigns;

struct Res {
    int v;
    Res() { v = 0; }
    Res(int x) { v = x; }
    Res(const ref Res o) {
        v = o.v;
        // SAFETY: the test driver owns the counter.
        unsafe { copies += 1; }
    }
    Res(move Res o) { v = o.v; o.v = -1; }
    void operator=(const ref Res o) {
        v = o.v;
        // SAFETY: the test driver owns the counter.
        unsafe { assigns += 1; }
    }
    void operator=(move Res o) { v = o.v; o.v = -1; }
    ~Res() {}
}

struct Holder {
    Res[2] rs;
}

int main() {
    // SAFETY: the test driver owns the counters and reads its own values.
    unsafe {
        Holder a = {};
        a.rs[0] = Res(1);
        a.rs[1] = Res(2);
        int before = copies;
        Holder b = a;
        if copies != before + 2 { puts(c"array copy count"); return 1; }
        if b.rs[0].v != 1 or b.rs[1].v != 2 { puts(c"array copy value"); return 2; }
        before = assigns;
        b = a;
        if assigns != before + 2 { puts(c"array assign count"); return 3; }
        Holder c = {};
        c = b;
        if c.rs[1].v != 2 { puts(c"array assign value"); return 4; }
        puts(c"derived array member ok");
    }
    return 0;
}
