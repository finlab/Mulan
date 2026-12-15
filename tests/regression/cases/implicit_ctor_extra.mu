unit implicit_ctor_extra;

struct S {
    int v;
}

nocopy nomove struct T {
    int v;
    implicit T(S s) { v = s.v; }
}

struct CR {
    int v;
    implicit CR(const ref S s) { v = s.v + 1; }
}

struct Pair {
    int x;
    int y;
    Pair(T t, CR c) { x = t.v; y = c.v; }
}

class Box {
    int v;
    Box(CR c) { v = c.v; }
    int get() const { return v; }
}

struct Holder {
    T t;
}

struct Ranked {
    int which;
    Ranked(T t) { which = 1; }
    Ranked(int i) { which = 2; }
}

struct Vec {
    int total;
    implicit Vec(Elements<int> xs) {
        int t = 0;
        for x in xs { t = t + x; }
        total = t;
    }
}

int take(T t) { return t.v; }

int main() {
    S s = {5};
    T t = s;
    if t.v != 5 { return 1; }
    CR c = s;
    if c.v != 6 { return 2; }
    Pair p = Pair(s, s);
    if p.x != 5 or p.y != 6 { return 3; }
    Box b = new Box(s);
    if b.get() != 6 { return 4; }
    Holder h = {t = s};
    if h.t.v != 5 { return 5; }
    T[2] arr = [s, s];
    if arr[0].v != 5 or arr[1].v != 5 { return 6; }
    if take(s) != 5 { return 7; }
    auto still_s = s;
    if still_s.v != 5 { return 8; }
    Ranked exact = Ranked(5);
    Ranked via_implicit = Ranked(s);
    if exact.which != 2 or via_implicit.which != 1 { return 9; }
    const S cs = {7};
    CR from_const = cs;
    if from_const.v != 8 { return 10; }
    Vec empty = [];
    Vec three = [1, 2, 3];
    if empty.total != 0 or three.total != 6 { return 11; }
    return 0;
}
