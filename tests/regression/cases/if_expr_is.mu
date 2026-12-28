unit if_expr_is;

use cstd.stdio;

variant Pick {
    A int;
    B int;
}

variant Pair {
    Both int, int;
    None;
}

unsafe int live = 0;

interface Shape {
    int area() const;
}

class Circle : Shape {
    int r;

    Circle(int radius) {
        r = radius;
        // SAFETY: test counter.
        unsafe { live += 1; }
    }

    int area() const { return r * r; }

    ~Circle() {
        // SAFETY: test counter.
        unsafe { live -= 1; }
    }
}

Shape make_shape(int r) { return new Circle(r); }

int pick(Pick p) {
    return if p is A(x) { x + 1 } else if p is B(y) { y * 2 } else { 0 };
}

int picked_auto(Pick p) {
    auto v = if p is A(x) { x + 10 } else { 5 };
    return v;
}

int chained_auto(Pick p) {
    auto v = if p is A(x) { x + 1 } else if p is B(y) { y * 2 } else { 0 };
    return v;
}

int sum_pair(Pair p) {
    return if p is Both(a, b) { a + b } else { -1 };
}

int early(Pick p) {
    int y = if p is A(x) { return x * 10; } else { 3 };
    return y;
}

int move_pick(Pick p) {
    return if move p is A(x) { x + 100 } else { -1 };
}

int area_of(Shape s) {
    return if s is Circle c { c.area() } else { -1 };
}

int area_auto(Shape s) {
    auto a = if s is Circle c { c.area() + 1 } else { 0 };
    return a;
}

int rvalue_area() {
    return if make_shape(4) is Circle c { c.area() } else { 0 };
}

int main() {
    int ok = 0;
    Pick a = Pick.A(4);
    Pick b = Pick.B(3);
    if pick(a) == 5 and pick(b) == 6 { ok += 1; }
    if picked_auto(a) == 14 and picked_auto(b) == 5 { ok += 1; }
    if chained_auto(a) == 5 and chained_auto(b) == 6 { ok += 1; }
    Pair both = Pair.Both(2, 7);
    Pair none = Pair.None;
    if sum_pair(both) == 9 and sum_pair(none) == -1 { ok += 1; }
    if early(a) == 40 and early(b) == 3 { ok += 1; }
    if move_pick(a) == 104 and move_pick(b) == -1 { ok += 1; }
    Shape cs = new Circle(3);
    Shape ns = null;
    if area_of(cs) == 9 and area_of(ns) == -1 { ok += 1; }
    if area_auto(cs) == 10 and area_auto(ns) == 0 { ok += 1; }
    if rvalue_area() == 16 { ok += 1; }
    cs = null;
    // SAFETY: test counter.
    unsafe { if live != 0 { printf(c"leak=%d\n", live); return 1; } }
    // SAFETY: test driver only writes to stdout.
    unsafe { printf(c"ok=%d\n", ok); }
    return 0;
}
