unit issue270_nocopy_is_binding;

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
    if v is A(x) {
        return x.v;
    }
    return 0;
}
