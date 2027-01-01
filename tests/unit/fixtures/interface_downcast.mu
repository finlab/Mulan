interface I {
    int id() const;
}

interface J : I {
    int size() const;
}

class A : J {
    int v;

    A(int x) { v = x; }
    int id() const { return v; }
    int size() const { return 5; }
}

class B : I {
    int v;

    B(int x) { v = x; }
    int id() const { return v; }
}

int main() {
    A a = new A(3);
    I i = a;
    int r = 0;
    if (i is J) {
        J j = i as J;
        r = r + j.size();
    }
    if (i is I) {
        r = r + 1;
    }
    B b = new B(4);
    I ib = b;
    if (ib is J) {
        r = r + 100;
    }
    return r - 6;
}

