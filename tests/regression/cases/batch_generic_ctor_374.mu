unit batch_generic_ctor_374;
struct S<T> {
    T a;
    int b;
    S(T x) : a(x), b(1) { }
    S(T x, int y) : a(x), b(y) { }
}
int main() { S<int> s = S<int>(4, 7); return s.a - 4 + s.b - 7; }
