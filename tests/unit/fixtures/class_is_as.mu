interface I {
    int f() const;
}

class C : I {
    C() { }
    int f() const { return 1; }
}

class D {
    D() { }
}

int main() {
    C c = new C();
    if (c is C) == false { return 1; }
    C d = c as C;
    if d.f() != 1 { return 2; }

    I i = c as I;
    if i.f() != 1 { return 3; }

    C n = null;
    if n is C { return 4; }

    if c is D { return 5; }
    if n is D { return 6; }

    I empty = null;
    if empty is D { return 7; }
    return 0;
}