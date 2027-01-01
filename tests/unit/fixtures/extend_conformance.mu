interface I {
    int f() const;
}

class C {
    int v;

    C() { v = 5; }
    int f() const { return v; }
}

extend C with I;

int main() {
    C c = new C();
    I ci = c;
    if ci.f() != 5 { return 2; }
    return 0;
}