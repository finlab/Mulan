unit implicit_ctor;

use cstd.stdio;

struct S {
    int v;
    implicit S(int x) { v = x; }
}

struct Holder {
    S s;
}

struct CR {
    int v;
    implicit CR(const ref S s) { v = s.v + 1; }
}

int take(S s) { return s.v; }

S make() {
    S s = 11;
    return s;
}

int main() {
    S a = 5;
    Holder h = {s = 6};
    S[2] arr = [7, 8];
    S lv = 3;
    CR c = lv;
    int b = take(9);
    S m = make();
    // SAFETY: writes to stdout through C stdio.
    unsafe {
        printf(c"%d %d %d %d %d %d %d\n", a.v, h.s.v, arr[0].v, arr[1].v, c.v, b, m.v);
    }
    return 0;
}
