unit overload_method_ambiguous;

struct S {
    int v;
    int f(S o) { return o.v; }
    int f(const ref S o) { return o.v; }
}

int main() {
    S s = S(1);
    return s.f(s);
}
