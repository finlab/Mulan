unit overload_value;

struct S { int v; }

int f(S s) { return s.v; }
int f(int x) { return x; }

int main() {
    auto p = f;
    return 0;
}
