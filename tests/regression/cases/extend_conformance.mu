unit extend_conformance;

use cstd.stdio;

interface IShow {
    int show();
}

struct Plain {
    int v;
    int show() { return v; }
}

class Obj {
    int v;
    Obj(int x) { v = x; }
    int show() { return v; }
}

// Retroactive conformance: both types satisfy IShow after the fact (S12.4).
extend Plain with IShow;
extend Obj with IShow;

int use_show<T>(T x) where T: IShow { return x.show(); }

int main() {
    // SAFETY: the test uses stdout.
    unsafe {
        Plain p = {};
        p.v = 7;
        if use_show<Plain>(p) != 7 { puts(c"struct extend"); return 1; }

        Obj o = new Obj(9);
        IShow i = o;
        if i.show() != 9 { puts(c"dynamic extend"); return 2; }
        if use_show<Obj>(o) != 9 { puts(c"generic extend"); return 3; }
        puts(c"extend conformance ok");
    }
    return 0;
}
