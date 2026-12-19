unit static_method_value_generic;

type Fn = (int) => int;

struct S {
    static T f<T>(T a) { return a; }
}

int main() {
    Fn f = S.f;
    return f(1);
}
