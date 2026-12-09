unit overload_method_duplicate;

struct S {
    int v;
    int f(int x) { return x; }
    int f(int y) { return y; }
}

int main() {
    S s = S(1);
    return s.f(1);
}
