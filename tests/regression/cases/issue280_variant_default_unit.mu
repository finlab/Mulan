unit issue280_variant_default_unit;

variant V {
    A;
    B int;
}

int main() {
    V v = V();
    int r = match v {
        V.A: 0;
        V.B(x): x;
    };
    if r != 0 { return 1; }
    return 0;
}
