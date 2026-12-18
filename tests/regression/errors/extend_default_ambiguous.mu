unit extend_default_ambiguous;

interface I1 {
    int foo() const { return 1; }
}

interface I2 {
    int foo() const { return 2; }
}

struct S {
    int v;
}

extend S with I1;
extend S with I2;

int main() {
    S s = {};
    return s.foo();
}
