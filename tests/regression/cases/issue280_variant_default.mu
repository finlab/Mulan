unit issue280_variant_default;

struct S {
    int x;
    S() { x = 1; }
}

variant V {
    A S;
    B;
}

int main() {
    V v = V();
    int r = match v {
        V.A(s): s.x;
        V.B: 0;
    };
    if r != 1 { return 1; }
    V w = V();
    r = match w {
        V.A(s): s.x;
        V.B: 0;
    };
    if r != 1 { return 2; }
    return 0;
}
