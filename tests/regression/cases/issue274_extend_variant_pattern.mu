unit issue274_extend_variant_pattern;

variant V {
    A int;
    B;
}

extend V {
    int get() const {
        return match this {
            V.A(x): x;
            B: 0;
        };
    }
}

int main() {
    V v = V.A(3);
    if v.get() != 3 { return 1; }
    V w = V.B;
    if w.get() != 0 { return 2; }
    return 0;
}
