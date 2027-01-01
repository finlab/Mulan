interface I {
    int f() const;
}

class C : I {
    C() { }
    int f() const { return 1; }
}

int main() {
    C c = null;
    match c {
        null: { }
        else: { return 1; }
    }

    I i = null;
    match i {
        null: { }
        else: { return 2; }
    }

    C live = new C();
    match live {
        null: { return 3; }
        else: { }
    }
    return 0;
}