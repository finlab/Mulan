unit issue270_nocopy_payload_value;

nocopy struct S {
    int v;
    S(int x) { v = x; }
}

variant V {
    A S;
    B;
}

int main() {
    V v = V.A(S(1));
    int r = match v {
        V.A(x): x.v;
        V.B: 0;
    };
    return r - 1;
}
