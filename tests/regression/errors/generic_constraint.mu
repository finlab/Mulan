unit generic_constraint;

interface I { int f(); }

struct S { int x; }

int g<T>(T v) where T: I { return v.f(); }

int main() {
    S s = {1};
    return g(s);
}
