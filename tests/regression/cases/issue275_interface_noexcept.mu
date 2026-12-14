unit issue275_interface_noexcept;

// `noexcept` is part of the interface method signature; bodyless and default methods accept it.
interface I {
    int f() noexcept;
}

interface J {
    int g() noexcept { return 2; }
}

class C : I {
public:
    int v;
    C(int x) { v = x; }
    int f() noexcept { return v; }
}

class D : J {}

int main() {
    C c = new C(3);
    I i = c;
    if i.f() != 3 { return 1; }
    D d = new D();
    J j = d;
    if j.g() != 2 { return 2; }
    return 0;
}
