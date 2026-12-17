unit batch_ctor_delegate_378;
class C {
    public int a;
    public int b;
    C() : C(1, 2) { }
    C(int x, int y) : a(x), b(y) { }
}
int main() { C c = new C(); return c.a - 1 + c.b - 2; }
