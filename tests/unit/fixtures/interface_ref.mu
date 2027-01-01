interface I {
    void bump(ref int x);
}

class C : I {
    C() { }
    void bump(ref int x) { x = x + 1; }
}

int main() {
    C c = new C();
    I i = c;
    int a = 1;
    i.bump(a);
    return a - 2;
}