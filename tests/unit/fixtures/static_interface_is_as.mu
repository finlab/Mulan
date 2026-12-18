interface I {
    int f() const;
}

class C : I {
    C() { }
    int f() const { return 1; }
}

int main() {
    C c = new C();
    I i = c;
    if (i is C) == false { return 1; }
    C d = i as C;
    if d.f() != 1 { return 2; }

    I empty = null;
    if empty is C { return 3; }
    return 0;
}