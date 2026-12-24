interface I {
    int get() const;
}

const class A : I, Exception {
    private int v;
    A(int x) { v = x; }
    int get() const { return v; }
}

const class B : I, Exception {
    private int v;
    B(int x) { v = x; }
    int get() const { return v; }
}

int main() {
    A a = new A(5);
    dynamic I d = a;
    int r = 0;
    if (d is A) {
        r = r + 1;
    }
    if (not (d is B)) {
        r = r + 2;
    }
    A e = d as A;
    r = r + e.get();
    try {
        B bad = d as B;
    } catch (TypeCastException err) {
        r = r + 10;
    }
    return r - 18;
}
