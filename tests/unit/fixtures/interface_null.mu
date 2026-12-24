interface I {
    int f() const;
}

class C : I {
    C() { }
    int f() const { return 1; }
}

class D {
    D() { }
    int g() const { return 2; }
}

int main() {
    dynamic I i = null;
    if i != null { return 1; }
    bool caught = false;
    try {
        int x = i.f();
    } catch (NullReferenceException e) {
        caught = true;
    }
    if caught == false { return 2; }

    D d = null;
    try {
        int y = d.g();
    } catch (NullReferenceException e) {
        return 0;
    }
    return 3;
}