interface I {
    int get() const;
}

class Flag {
    int v;

    Flag() { v = 0; }
    void bump() { v = v + 1; }
    int get() const { return v; }
}

class C : I {
    Flag f;

    C(Flag p) { f = p; }
    ~C() { f.bump(); }
    int get() const { return f.get(); }
}

int helper(Flag f) {
    C c = new C(f);
    I d = c;
    return d.get();
}

int main() {
    Flag f = new Flag();
    int a = helper(f);
    return f.get() - 1 + a;
}
