unit static_method_value_move;

type Fn = (int) => int;

struct S {
    static int f(move int a) { return a; }
}

int main() {
    Fn f = S.f;
    return f(1);
}
