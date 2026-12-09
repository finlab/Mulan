unit interface_override_overload;

// `override` matches inherited interface methods by signature: overriding one overload keeps
// the other inherited default (S09.3.R02.11).

interface Base {
    virtual int f(int x) { return x; }
    virtual int f(bool b) { return 1; }
}

interface Child : Base {
    override int f(int x) { return x + 10; }
}

class C : Child {
    C() { }
}

int main() {
    C c = new C();
    dynamic Base b = c;
    if (b.f(1) != 11) { return 1; }
    if (b.f(true) != 1) { return 2; }
    return 0;
}
