unit static_method_value_private;

type Fn = (int) => int;

struct S {
private:
    static int f(int a) { return a; }
}

int main() {
    Fn f = S.f;
    return f(1);
}
