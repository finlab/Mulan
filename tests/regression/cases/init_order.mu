unit init_order;

unsafe int order;

int tick(int value) {
    // SAFETY: test-only global accumulator, single-threaded.
    unsafe { order = order * 10 + value; }
    return value;
}

void reset_order() {
    // SAFETY: test-only global accumulator, single-threaded.
    unsafe { order = 0; }
}

int read_order() {
    // SAFETY: test-only global accumulator, single-threaded.
    unsafe { return order; }
}

struct Grid {
    int[2] row;
    int[2][2] rows;
}

struct Data {
    const int a = tick(1);
    int b;
    int c;
}

struct Pair {
    int x;
    int y;
}

struct WithUnion {
    union {
        int i;
        float f;
    };
    int tag;
}

union U {
    int i;
    double d;
}

variant V {
    A;
    B int;
}

enum E {
    First,
    Second
}

struct GenBox<T> {
    const T v = T();
    int n;
}

class Empty {
    int x;
}

type FP = (int) => int;
type Del = delegate (int) => int;

int main() {
    int izer = int();
    bool b0 = bool();
    double d0 = double();
    E ev = E();
    String sv = String();
    Pair p0 = Pair();
    U u0 = U();
    V v0 = V();
    FP fp = FP();
    Del del = Del();
    Empty c = new Empty;
    int[] dyn = null;
    if izer != 0 or b0 or d0 != 0.0 { return 2; }
    if ev != E.First or sv.length() != 0 { return 3; }
    if p0.x != 0 or p0.y != 0 { return 4; }
    if fp != null or del != null or c == null or dyn != null { return 5; }

    int[2][3] n = [[1, 2], [3]];
    Grid g = {[1, 2], [[3, 4], [5, 6]]};
    if g.rows[1][1] != 6 or n[1][2] != 0 or n[1][0] != 3 { return 6; }

    // Omitted DMI a=tick(1) and explicit b/c evaluate in declaration order.
    reset_order();
    Data d = {c = tick(3), b = tick(4)};
    if read_order() != 143 or d.a != 1 or d.b != 4 or d.c != 3 { return 7; }

    // Named aggregate construction also evaluates in declaration order.
    reset_order();
    Pair p = Pair(y = tick(2), x = tick(1));
    if read_order() != 12 or p.x != 1 or p.y != 2 { return 8; }

    WithUnion w1 = {f = 1.0, tag = 2};
    WithUnion w2 = WithUnion(f = 1.0, tag = 3);
    WithUnion w3 = {i = 4, tag = 5};
    if w1.f != 1.0 or w1.tag != 2 or w2.f != 1.0 or w2.tag != 3 { return 9; }
    if w3.i != 4 or w3.tag != 5 { return 10; }

    U u = {d = 1.5};
    U u2 = U(i = 9);
    if u.d != 1.5 or u2.i != 9 { return 11; }

    int tag = match v0 {
        A: 0;
        B(x): 1;
    };
    if tag != 0 { return 12; }

    GenBox<int> gb = {n = 2};
    GenBox<int> gb0 = GenBox<int>();
    if gb.v != 0 or gb.n != 2 or gb0.v != 0 or gb0.n != 0 { return 13; }
    return 0;
}
