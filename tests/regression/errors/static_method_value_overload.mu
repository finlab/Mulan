unit static_method_value_overload;

type Fn = (int) => int;

struct S {
    static int f(int a) { return a; }
    static int f(int a, int b) { return a + b; }
}

int main() {
    Fn f = S.f;
    return f(1);
}
