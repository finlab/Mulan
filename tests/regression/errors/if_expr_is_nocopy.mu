unit if_expr_is_nocopy;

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
    int x = if v is A(s) { s.v } else { 0 };
    return x;
}
