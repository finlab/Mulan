unit static_method_value_missing;

type Fn = (int) => int;

struct S {
    static int f(int a) { return a; }
}

int main() {
    Fn g = S.missing;
    return g(1);
}
