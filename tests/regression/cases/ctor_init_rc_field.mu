unit ctor_init_rc_field;

use cstd.stdio;

type Get = delegate () => int;

class Cell {
    int n;
    Cell(int x) { n = x; }
    ~Cell() { }
}

struct Holder {
    Get g;
    Holder(Get x) : g(x) { }
}

struct CellHolder {
    Cell c;
    CellHolder(Cell x) : c(x) { }
}

Holder build() {
    int v = 21;
    Get g = lambda [v] () => v;
    return Holder(g);
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        {
            int v = 7;
            Get g = lambda [v] () => v;
            Holder h = Holder(g);
            if h.g() != 7 { printf(c"delegate\n"); return 1; }
        }

        Holder h2 = build();
        if h2.g() != 21 { printf(c"delegate outlived\n"); return 2; }

        int v3 = 42;
        Holder h3 = Holder(lambda [v3] () => v3 + 1);
        if h3.g() != 43 { printf(c"owned delegate\n"); return 3; }

        CellHolder ch = CellHolder(new Cell(9));
        if ch.c.n != 9 { printf(c"class field\n"); return 4; }

        printf(c"ctor init rc ok\n");
    }
    return 0;
}