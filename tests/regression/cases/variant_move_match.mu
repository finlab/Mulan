unit variant_move_match;

use cstd.stdio;

struct Res {
    int v;
    Res() { v = 0; }
    Res(int x) { v = x; }
    Res(const ref Res o) { v = o.v; }
    Res(move Res o) { v = o.v; o.v = -1; }
    void operator=(const ref Res o) { v = o.v; }
    void operator=(move Res o) { v = o.v; o.v = -1; }
    ~Res() {}
}

variant Slot { Full Res; Empty; }

int main() {
    // SAFETY: the test driver reads its own values.
    unsafe {
        Slot a = Full(Res(5));
        int got = 0;
        match move a {
            Full(r): { got = r.v; }
            Empty: { return 1; }
        }
        if got != 5 { puts(c"match move value"); return 2; }
        Slot b = Full(Res(7));
        if move b is Full(r) {
            if r.v != 7 { puts(c"is move value"); return 3; }
        } else {
            return 4;
        }
        puts(c"variant move match ok");
    }
    return 0;
}
