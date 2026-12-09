unit overload_ambiguous;

struct S { int v; }

int g(S s) { return s.v; }
int g(const ref S s) { return s.v; }

int main() {
    S a = S(1);
    return g(a);
}
