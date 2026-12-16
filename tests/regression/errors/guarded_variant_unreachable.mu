unit guarded_variant_unreachable;
variant V { A int; B; }
int f(V v) {
    return match v {
        V.A(x) if x > 0: 1;
        V.A(y): 2;
        V.A(z): 3;
        V.B: 0;
    };
}
int main() { return f(V.A(1)); }
